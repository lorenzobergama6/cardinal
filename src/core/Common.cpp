#include "Common.h"
#include "SqlText.h"
#include <random>
#include <algorithm>
#include <cctype>
#include <format>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <sys/file.h>
#include <unistd.h>
#endif
std::string env(const char *key) {
    auto p = std::getenv(key);
    return p ? p : "";
}

std::string lowerCase(std::string s) {
    for (char &c : s)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string nowUtc() {
    return std::format("{:%FT%TZ}",
                       std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
}

fs::path appDataDir() {
    fs::path dir = env("CARDINAL_HOME");
    if (dir.empty()) {
#ifdef _WIN32
        dir = env("APPDATA");
#else
        dir = env("HOME");
#ifdef __APPLE__
        if (!dir.empty())
            dir /= "Library/Application Support";
#else
        if (!env("XDG_DATA_HOME").empty())
            dir = env("XDG_DATA_HOME");
        else if (!dir.empty())
            dir /= ".local/share";
#endif
#endif
        if (dir.empty())
            throw std::runtime_error("Set CARDINAL_HOME");
        // Keep using an existing profile until a Cardinal directory is created.
        const auto root = dir;
        dir /= "cardinal";
        if (!fs::exists(dir)) {
            for (const auto *legacy : {"rowfinch", "odbeaver/odbeaver"}) {
                if (fs::is_directory(root / legacy)) {
                    dir = root / legacy;
                    break;
                }
            }
        }
    }
    if (fs::create_directories(dir))
        fs::permissions(dir, fs::perms::owner_all);
    return dir;
}

std::string readFile(const fs::path &p) {
    std::ifstream f(p, std::ios::binary);
    if (!f)
        throw std::runtime_error("Cannot open " + p.string());
    f.exceptions(std::ios::badbit);
    std::string text;
    char buf[8192];
    while (f.read(buf, sizeof buf) || f.gcount())
        text.append(buf, f.gcount());
    return text;
}

void atomicWrite(const fs::path &path, const std::function<void(std::ostream &)> &write) {
    auto tmp = path;
    tmp += ".tmp-" + std::to_string(std::random_device{}());
#ifdef _WIN32
    auto h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        throw std::runtime_error("Cannot create " + tmp.string());
    CloseHandle(h);
#else
    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0)
        throw std::runtime_error("Cannot create " + tmp.string());
    close(fd);
#endif
    try {
        std::ofstream out;
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out.open(tmp, std::ios::binary);
        write(out);
        out.close();
#ifdef _WIN32
        if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("Cannot replace " + path.string());
#else
        fs::rename(tmp, path);
#endif
    } catch (...) {
        std::error_code ec;
        fs::remove(tmp, ec);
        throw;
    }
}

struct Lock {
#ifdef _WIN32
    HANDLE handle;

    explicit Lock(fs::path p) {
        handle =
            CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE)
            throw std::runtime_error("Settings busy");
    }

    ~Lock() { CloseHandle(handle); }
#else
    int fd;

    explicit Lock(fs::path p) {
        fd = open(p.c_str(), O_RDWR | O_CREAT, 0600);
        if (fd < 0 || flock(fd, LOCK_EX)) {
            if (fd >= 0)
                close(fd);
            throw std::runtime_error("Cannot lock settings");
        }
    }

    ~Lock() { close(fd); }
#endif
};

Json loadJson(std::string name, Json fallback) {
    auto path = appDataDir() / name;
    if (!fs::exists(path))
        return fallback;
    auto j = Json::parse(readFile(path));
    if (fallback.is_array() ? !j.is_array() : !j.is_object())
        throw std::runtime_error("Invalid " + name);
    return j;
}

void updateJson(std::string name, const std::function<void(Json &)> &edit, Json fallback) {
    Lock lock(appDataDir() / (name + ".lock"));
    auto j = loadJson(name, fallback);
    edit(j);
    atomicWrite(appDataDir() / name, [&](auto &f) { f << j.dump(2); });
}

// Keep value offsets so editing credentials leaves other driver options intact.
std::vector<ConnectionAttribute> connectionAttributes(const std::string &cs) {
    std::vector<ConnectionAttribute> result;
    for (size_t i = 0; i < cs.size();) {
        auto end = cs.find_first_of("=;", i);
        if (end == std::string::npos)
            break;
        if (cs[end] == ';') {
            i = end + 1;
            continue;
        }
        auto key = lowerCase(trim(cs.substr(i, end - i)));
        const auto start = end + 1;
        std::string value;
        i = cs.find_first_not_of(" \t\r\n", end + 1);
        if (i < cs.size() && cs[i] == '{') {
            ++i;
            while (i < cs.size()) {
                char c = cs[i++];
                if (c == '}') {
                    if (i == cs.size() || cs[i] != '}')
                        break;
                    ++i;
                }
                value += c;
            }
            i = cs.find(';', i);
        } else {
            i = cs.find(';', start);
            value = cs.substr(start, i - start);
        }
        result.push_back({std::move(key), std::move(value), start, std::min(i, cs.size())});
        if (i == std::string::npos)
            break;
        ++i;
    }
    return result;
}

std::string connectionValue(const std::string &value, bool alwaysBrace) {
    if (!alwaysBrace && value.find_first_of(";{}") == std::string::npos && trim(value) == value)
        return value;
    std::string prefix = "{";
    for (char c : value) {
        prefix += c;
        if (c == '}')
            prefix += c;
    }
    return prefix + "}";
}

// References stand for the entire string. Never interpolate into ODBC attributes.
static constexpr bool environmentReference(const std::string &cs) {
    if (!cs.starts_with("env:"))
        return false;
    constexpr std::string_view prefix = "env:CARDINAL_DB_";
    if (!cs.starts_with(prefix) || cs.size() == prefix.size() ||
        cs.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_", prefix.size()) != std::string::npos)
        throw std::invalid_argument("Expected env:CARDINAL_DB_NAME");
    return true;
}

std::string connectionForOpen(const std::string &input, const std::string &driver) {
    if (!environmentReference(input))
        return withDriver(input, driver);
    auto value = env(input.c_str() + 4);
    if (isBlank(value))
        throw std::invalid_argument("Connection environment variable is missing or empty");
    return withDriver(value, driver);
}

std::string withDriver(const std::string &cs, const std::string &driver) {
    if (driver.empty())
        return cs;
    for (const auto &a : connectionAttributes(cs))
        if (a.key == "driver" || a.key == "dsn" || a.key == "filedsn")
            return cs;
    return "Driver=" + connectionValue(driver, true) + ";" + cs;
}

namespace ConnectionStore {
std::vector<SavedConnection> load() {
    std::vector<SavedConnection> result;
    for (auto &c : loadJson("connections.json"))
        result.push_back({c.at("name").get<std::string>(), c.at("connection_string").get<std::string>(),
                          c.value("driver", "")});
    return result;
}

std::optional<SavedConnection> get(const std::string &name) {
    for (auto &c : load())
        if (c.name == name)
            return c;
    return {};
}

void upsert(const SavedConnection &c) {
    if (c.name.empty() || isBlank(c.connectionString))
        throw std::invalid_argument("Name and connection string required");
    if (!environmentReference(c.connectionString)) {
        for (const auto &a : connectionAttributes(c.connectionString)) {
            auto key = a.key;
            std::erase_if(key, [](char ch) { return ch == ' ' || ch == '_' || ch == '-'; });
            if (!a.value.empty() &&
                (key.ends_with("pwd") || key.ends_with("password") || key.ends_with("token") ||
                 key.ends_with("secret") || key == "apikey" || key == "accesskey" || key == "passphrase"))
                throw std::invalid_argument("Use env:CARDINAL_DB_NAME instead of saving credentials");
        }
    }
    updateJson("connections.json", [&](Json &j) {
        for (auto &item : j.elements())
            if (item.at("name").get<std::string>() == c.name) {
                item["connection_string"] = c.connectionString;
                item["driver"] = c.driver;
                return;
            }
        j.push_back({{"name", c.name}, {"connection_string", c.connectionString}, {"driver", c.driver}});
    });
}

bool remove(const std::string &name) {
    bool found = false;
    updateJson("connections.json", [&](Json &j) {
        for (auto it = j.begin(); it != j.end(); ++it)
            if (it->at("name") == name) {
                j.elements().erase(it);
                found = true;
                break;
            }
    });
    return found;
}
} // namespace ConnectionStore

namespace HistoryStore {
std::vector<HistoryEntry> load() {
    std::vector<HistoryEntry> out;
    for (auto &h : loadJson("history.json"))
        out.push_back({h.at("time").get<std::string>(), h.at("connection").get<std::string>(),
                       h.at("sql").get<std::string>(), h.value("error", ""), h.value("ok", true),
                       h.value("rows", 0LL), h.value("ms", 0LL)});
    return out;
}

void append(const std::vector<HistoryEntry> &v) {
    updateJson("history.json", [&](Json &j) {
        for (auto &h : v)
            j.push_back({{"time", h.time},
                         {"connection", h.connection},
                         {"sql", h.sql},
                         {"error", h.error},
                         {"rows", h.rows},
                         {"ms", h.elapsedMs},
                         {"ok", h.ok}});
        if (j.size() > 1000)
            j.elements().erase(j.begin(), j.end() - 1000);
    });
}

void clear() {
    updateJson("history.json", [](Json &j) { j.elements().clear(); });
}
} // namespace HistoryStore

std::string checkReadOnly(const std::string &sql) {
    static constexpr std::string_view allowed[]{"select", "with",    "show",   "describe",
                                                "desc",   "explain", "values", "table"};
    static constexpr std::string_view forbidden[]{
        "insert",  "update", "delete", "merge",   "drop", "alter",  "create", "truncate", "grant", "revoke",
        "replace", "call",   "exec",   "execute", "copy", "attach", "vacuum", "pragma",   "set",   "into"};
    bool first = true, end = false;
    for (auto t : sqltext::tokenize(sql)) {
        if (t.type == sqltext::Tok::Comment)
            continue;
        auto word = lowerCase(sql.substr(t.start, t.end - t.start));
        if (word == ";") {
            end = true;
            continue;
        }
        if (end || (first && !std::ranges::contains(allowed, word)) || std::ranges::contains(forbidden, word))
            return "Expected one read-only query";
        first = false;
    }
    return first ? "Empty SQL" : "";
}
