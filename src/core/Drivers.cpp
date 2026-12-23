#include "Drivers.h"
#include "Catalog.h"
#include "OdbcConnection.h"
#include <random>
#ifdef HAVE_INSTALLER
#include <curl/curl.h>
#include <archive.h>
#include <archive_entry.h>
#endif
std::string driversDir() {
    return (appDataDir() / "drivers").string();
}

std::vector<DriverInfo> listDrivers() {
    std::vector<DriverInfo> out;
    for (auto &n : OdbcConnection::systemDrivers()) {
        DriverInfo d;
        d.name = n;
        d.source = "system";
        d.installed = true;
        d.tmpl = "Driver={" + n + "};Server=localhost;Database=;Uid=;Pwd=;";
        out.push_back(d);
    }
#ifdef _WIN32
    std::string os = "windows";
#elif defined(__APPLE__)
    std::string os = "macos";
#else
    std::string os = "linux";
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
    std::string arch = "arm64";
#elif defined(__x86_64__) || defined(_M_X64)
    std::string arch = "x86_64";
#else
    std::string arch = "unknown";
#endif
    auto registry = loadJson("installed_drivers.json", Json::object());
    for (auto &item : loadJson("drivers.json", Json::parse(catalog))) {
        DriverInfo d;
        d.name = item.at("name").get<std::string>();
        d.description = item.value("description", "");
        d.tmpl = item.at("template").get<std::string>();
        d.match = lowerCase(item.value("match", d.name));
        d.website = item.value("website", "");
        d.library = item.at("library").value(os, "");
        d.url = item.at("downloads").value(os + "-" + arch, "");
        d.path = registry.value(d.name, "");
        d.installed = !d.path.empty() && fs::is_regular_file(d.path);
        d.source = d.installed ? "downloaded" : "catalog";
        if (d.installed) {
            auto p = d.tmpl.find("{DRIVER}");
            if (p != std::string::npos)
                d.tmpl.replace(p, 8, connectionValue(d.path, true));
        }
#ifdef HAVE_INSTALLER
        d.downloadable = d.url.starts_with("https://") && !d.library.empty();
#endif
        out.push_back(d);
    }
    return out;
}
#ifdef HAVE_INSTALLER
static size_t receive(char *data, size_t n, size_t count, void *context) {
    auto &bytes = *static_cast<std::string *>(context);
    size_t length = n * count;
    if (length > 256 * 1024 * 1024 - bytes.size())
        return 0;
    try {
        bytes.append(data, length);
        return length;
    } catch (...) {
        return 0;
    }
}
#endif
std::string installDriver([[maybe_unused]] const std::string &name) {
#ifdef HAVE_INSTALLER
    for (auto &d : listDrivers())
        if (d.source != "system" && lowerCase(d.name) == lowerCase(name)) {
            if (!d.downloadable)
                throw std::runtime_error("No download for this platform");
            if (fs::path(d.library).filename() != d.library || d.library == "." || d.library == "..")
                throw std::runtime_error("Invalid library name");
            std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> c(curl_easy_init(), curl_easy_cleanup);
            if (!c)
                throw std::runtime_error("Cannot initialize download");
            std::string data;
            curl_easy_setopt(c.get(), CURLOPT_URL, d.url.c_str());
            curl_easy_setopt(c.get(), CURLOPT_FOLLOWLOCATION, 1L);
            curl_easy_setopt(c.get(), CURLOPT_MAXREDIRS, 5L);
            curl_easy_setopt(c.get(), CURLOPT_REDIR_PROTOCOLS_STR, "https");
            curl_easy_setopt(c.get(), CURLOPT_FAILONERROR, 1L);
            curl_easy_setopt(c.get(), CURLOPT_TIMEOUT, 120L);
            curl_easy_setopt(c.get(), CURLOPT_WRITEFUNCTION, receive);
            curl_easy_setopt(c.get(), CURLOPT_WRITEDATA, &data);
            auto rc = curl_easy_perform(c.get());
            if (rc != CURLE_OK)
                throw std::runtime_error(curl_easy_strerror(rc));
            std::unique_ptr<archive, decltype(&archive_read_free)> ar(archive_read_new(), archive_read_free);
            archive_read_support_filter_all(ar.get());
            archive_read_support_format_all(ar.get());
            if (archive_read_open_memory(ar.get(), data.data(), data.size()) != ARCHIVE_OK)
                throw std::runtime_error("Cannot open driver archive");
            archive_entry *entry;
            while (archive_read_next_header(ar.get(), &entry) == ARCHIVE_OK) {
                if (archive_entry_filetype(entry) != AE_IFREG ||
                    fs::path(archive_entry_pathname(entry)).filename() != d.library)
                    continue;
                fs::path dir = fs::path(driversDir()) / std::to_string(std::random_device{}());
                if (!fs::create_directories(dir))
                    throw std::runtime_error("Cannot stage driver");
                auto dest = dir / d.library;
                atomicWrite(dest, [&](std::ostream &f) {
                    char buf[65536];
                    int64_t total = 0;
                    for (;;) {
                        auto n = archive_read_data(ar.get(), buf, sizeof buf);
                        if (n < 0 || (total += n) > 512 * 1024 * 1024)
                            throw std::runtime_error("Failed to extract driver");
                        if (!n)
                            break;
                        f.write(buf, n);
                    }
                    if (!total)
                        throw std::runtime_error("Empty library");
                });
                updateJson(
                    "installed_drivers.json", [&](Json &j) { j[d.name] = dest.string(); }, Json::object());
                return dest.string();
            }
            throw std::runtime_error("Driver library missing from archive");
        }
    throw std::runtime_error("Unknown driver");
#else
    throw std::runtime_error("Driver installer disabled at build time");
#endif
}
