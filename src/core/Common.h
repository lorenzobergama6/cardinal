#pragma once
#include "Json.h"
#include <filesystem>
#include <fstream>
#include <optional>
#include <chrono>
#include <functional>

namespace fs = std::filesystem;
std::string env(const char *);
fs::path appDataDir();
std::string lowerCase(std::string);

constexpr bool isBlank(std::string_view text) {
    return text.find_first_not_of(" \t\r\n") == std::string_view::npos;
}

constexpr std::string trim(const std::string &s) {
    auto p = s.find_first_not_of(" \t\r\n");
    return p == std::string::npos ? "" : s.substr(p, s.find_last_not_of(" \t\r\n") - p + 1);
}

std::string readFile(const fs::path &);
void atomicWrite(const fs::path &, const std::function<void(std::ostream &)> &);
Json loadJson(std::string name, Json fallback = Json::array());
void updateJson(std::string name, const std::function<void(Json &)> &, Json fallback = Json::array());

struct SavedConnection {
    std::string name, connectionString, driver;
};

struct ConnectionAttribute {
    std::string key, value;
    size_t valueStart, valueEnd;
};

std::vector<ConnectionAttribute> connectionAttributes(const std::string &);
std::string connectionValue(const std::string &value, bool alwaysBrace = false);
std::string withDriver(const std::string &connectionString, const std::string &driver);
std::string connectionForOpen(const std::string &input, const std::string &driver);

namespace ConnectionStore {
std::vector<SavedConnection> load();
std::optional<SavedConnection> get(const std::string &);
void upsert(const SavedConnection &);
bool remove(const std::string &);
} // namespace ConnectionStore

struct HistoryEntry {
    std::string time, connection, sql, error;
    bool ok = true;
    int64_t rows = 0, elapsedMs = 0;
};

namespace HistoryStore {
std::vector<HistoryEntry> load();
void append(const std::vector<HistoryEntry> &);
void clear();
} // namespace HistoryStore

std::string nowUtc();
std::string checkReadOnly(const std::string &);
