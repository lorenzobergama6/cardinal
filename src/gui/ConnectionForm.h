#pragma once
#include "Drivers.h"
#include <algorithm>

struct ConnectionForm {
    struct Field {
        std::string key, label, value, hint;
    };

    std::vector<Field> fields;
    std::string tmpl;

    static bool matches(const DriverInfo &profile, const std::string &name) {
        if (profile.match.empty())
            return false;
        return name.contains(profile.match) ||
               (profile.match == "db2" && name.starts_with("ibm data server driver for odbc"));
    }

    static std::string canonical(std::string key) {
        key = lowerCase(key);
        if (key == "server" || key == "host" || key == "hostname" || key == "servername")
            return "server";
        if (key == "db" || key == "initial catalog")
            return "database";
        if (key == "user" || key == "user id" || key == "username")
            return "uid";
        return key == "password" ? "pwd" : key;
    }

    Field *lookup(const std::string &key) {
        auto id = canonical(key);
        for (auto &f : fields)
            if (canonical(f.key) == id)
                return &f;
        return nullptr;
    }

    void load(const std::string &cs, std::string driver = {}, const std::vector<DriverInfo> &drivers = {}) {
        *this = {};
        auto attrs = connectionAttributes(cs);
        for (const auto &a : attrs)
            if (a.key == "driver") {
                driver = a.value;
                break;
            }
        const auto name = lowerCase(driver);
        // Prefer an exact downloaded path over a family match for a registered driver.
        for (const auto &d : drivers) {
            if (d.source == "system")
                continue;
            if (!d.path.empty() && d.path == driver) {
                tmpl = d.tmpl;
                break;
            }
            if (matches(d, name)) {
                tmpl = d.tmpl;
                // The user may have both a downloaded and a system version of this driver.
                if (d.installed) {
                    for (const auto &a : connectionAttributes(tmpl))
                        if (a.key == "driver") {
                            tmpl.replace(a.valueStart, a.valueEnd - a.valueStart,
                                         connectionValue(driver, true));
                            break;
                        }
                }
            }
        }
        const bool generic = tmpl.empty();
        if (generic && !driver.empty())
            tmpl = "Driver={DRIVER};Server=localhost;Database=;Uid=;Pwd=;";
        if (auto pos = tmpl.find("{DRIVER}"); pos != std::string::npos)
            tmpl.replace(pos, 8, connectionValue(driver, true));
        fields.push_back({"DSN", "DSN", {}, {}});
        const std::string layout = generic ? "Server=;Port=;Database=;Uid=;Pwd=;" : tmpl;
        for (const auto &a : connectionAttributes(layout)) {
            if (a.key == "driver" || lookup(a.key))
                continue;
            auto split = layout.rfind(';', a.valueStart - 1);
            auto start = split == std::string::npos ? 0 : split + 1;
            auto key = trim(layout.substr(start, a.valueStart - 1 - start));
            std::string label = key;
            if (canonical(key) == "uid")
                label = "Username";
            else if (canonical(key) == "pwd")
                label = "Password";
            else if (a.key == "dbq" && (name.contains("text driver") || name.contains("dbase")))
                label = "Directory";
            else if (a.key == "dbq")
                label = name.contains("oracle") ? "TNS service name" : "File path";
            else if (a.key == "server" && name.contains("sql server"))
                label = "Server (host,port)";
            else if (a.key == "database" && (name.contains("sqlite") || name.contains("duckdb")))
                label = "Database file or :memory:";
            else if (a.key == "servernode")
                label = "Server node (host:port)";
            fields.push_back({key, label, {}, canonical(key) == "pwd" ? std::string{} : a.value});
        }
        for (const auto &a : attrs)
            if (auto *field = lookup(a.key))
                field->value = a.value;
    }

    std::string apply(const std::string &cs) {
        if (trim(cs).starts_with("env:"))
            return cs;
        auto attrs = connectionAttributes(cs);
        std::string result = cs;
        // Edit from right to left so earlier value offsets stay valid.
        for (auto it = attrs.rbegin(); it != attrs.rend(); ++it) {
            auto *field = lookup(it->key);
            if (!field || field->value == it->value)
                continue;
            if (field->value.empty()) {
                auto split = cs.rfind(';', it->valueStart - 1);
                size_t start = split == std::string::npos ? 0 : split + 1;
                result.erase(start, it->valueEnd - start + 1);
            } else {
                result.replace(it->valueStart, it->valueEnd - it->valueStart, connectionValue(field->value));
            }
        }
        if (!tmpl.empty() && std::ranges::all_of(fields, [](const Field &f) { return f.value.empty(); })) {
            // Keep options outside the form when resetting to the driver's template.
            std::string reset = tmpl;
            for (const auto &a : attrs) {
                if (a.key == "filedsn")
                    return result;
                if (a.key != "driver" && !lookup(a.key)) {
                    auto start = cs.rfind(';', a.valueStart - 1);
                    start = start == std::string::npos ? 0 : start + 1;
                    if (!reset.empty() && reset.back() != ';')
                        reset += ';';
                    reset += cs.substr(start, a.valueEnd - start);
                }
            }
            return reset;
        }
        for (const auto &field : fields) {
            if (field.value.empty() ||
                std::ranges::any_of(attrs, [&](const auto &a) { return lookup(a.key) == &field; }))
                continue;
            if (!result.empty() && result.back() != ';')
                result += ';';
            result += field.key + "=" + connectionValue(field.value) + ";";
        }
        return result;
    }
};
