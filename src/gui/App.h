#pragma once
// Cardinal GUI: Dear ImGui + GLFW + OpenGL3 on top of cardinal_core.
// Each workspace polls native ODBC operations or runs blocking work on one worker.
#include <GLFW/glfw3.h>
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "imgui_stdlib.h"
#include "Output.h"
#include "TableTools.h"
#include "Relations.h"
#include "Theme.h"
#include <map>
#include <iostream>
#include <format>
#include <algorithm>
#include <cmath>
#include <atomic>
#include <functional>
#include <memory>
#include <thread>
#include <set>
#include <numeric>
#include <deque>
#include "Common.h"
#include "Drivers.h"
#include "ConnectionForm.h"
#include "Editor.h"
#include "OdbcConnection.h"
#include "SqlText.h"

static std::string shortSql(const std::string &sql, size_t n = 28) {
    std::string out;
    size_t from = 0; // skip leading comments for tab titles
    for (const auto &t : sqltext::tokenize(sql)) {
        if (t.type != sqltext::Tok::Comment) {
            from = size_t(t.start);
            break;
        }
        from = sql.size();
    }
    for (size_t i = from; i < sql.size(); ++i) {
        char c = sql[i];
        if (c == '\n' || c == '\r' || c == '\t')
            c = ' ';
        if (c == ' ' && (out.empty() || out.back() == ' '))
            continue;
        out += c;
        if (out.size() >= n) {
            out += "...";
            break;
        }
    }
    return out;
}

struct TableNode {
    std::string display, name, schema, type;
    bool loaded = false, queued = false, failed = false;
    std::vector<std::string> colTypes;
    std::vector<std::string> colNames;
};

struct ResultTab {
    TableView view;
    std::map<std::pair<int, int>, Cell> edits;
    bool diagram = false;
    std::string filter;
    std::vector<int> visible;
    std::set<int> selected;
    int sortColumn = -1, anchor = -1;
    int gotoRow = 1;
    bool descending = false, dirty = true;
    int uid = 0;
    std::string title, error;
    QueryResult res;

    void rebuildVisible() {
        visible.clear();
        anchor = -1;
        const auto needle = lowerCase(filter);
        for (int i = 0; i < int(res.rows.size()); ++i) {
            if (needle.empty() || std::ranges::any_of(res.rows[i], [&](const Cell &cell) {
                    return lowerCase(cell.value_or("NULL")).contains(needle);
                }))
                visible.push_back(i);
        }
        if (sortColumn >= 0 && sortColumn < int(res.columns.size()) && visible.size() > 1)
            sortVisible();
        dirty = false;
    }

    void sortVisible() {
        const auto &type = res.types[sortColumn];
        // Parse each visible number once instead of twice per comparison.
        std::vector<long double> numbers;
        if (type == "integer" || type == "float" || type == "decimal") {
            numbers.resize(res.rows.size());
            for (int row : visible)
                if (const auto &cell = res.rows[row][sortColumn])
                    numbers[row] = std::strtold(cell->c_str(), nullptr);
        }
        std::stable_sort(visible.begin(), visible.end(), [&](int left, int right) {
            if (descending)
                std::swap(left, right);
            const auto &a = res.rows[left][sortColumn];
            const auto &b = res.rows[right][sortColumn];
            if (!a || !b)
                return a < b;
            if (numbers.empty())
                return *a < *b;
            const auto x = numbers[left], y = numbers[right];
            if (std::isnan(x) || std::isnan(y))
                return !std::isnan(x) && std::isnan(y);
            return x < y;
        });
    }
};

struct EditorTab {
    int id = 0;
    std::string title;
    Editor ed;
    std::string path;
    int savedVersion = 0;

    bool unsaved() const { return ed.version() != savedVersion && (!path.empty() || !ed.text().empty()); }

    std::vector<ResultTab> results;
    int forceResult = -1, activeResult = 0;
};

struct Outcome {
    std::string sql;
    QueryResult res;
    std::string err;
};

struct App {
    ImVec4 kErr, kDim, kOk;
    // ---- connection state
    OdbcConnection db;
    bool connected = false;
    std::string connLabel;
    std::vector<SavedConnection> saved;
    int selSaved = -1;
    std::string name, connStr, driver;
    std::vector<DriverInfo> drivers;
    // ---- editor tabs
    std::vector<std::unique_ptr<EditorTab>> tabs;
    int activeTab = 0, nextTabId = 1, nextResultUid = 1;
    int renameTab = -1;
    std::string renameBuf;
    bool openRename = false;
    static constexpr int pageSize = 1000;
    int maxRows = 10000;
    int cursorUid = 0, cursorLimit = 0;
    bool continueOnError = false;
    std::string status = "Not connected", exportPath = "result.csv";
    bool statusErr = false;
    // ---- schema
    std::vector<TableNode> tables;
    std::deque<size_t> colQueue;
    sqltext::SchemaView schemaView;
    std::string tableFilter;
    // ---- history
    std::vector<HistoryEntry> history;
    bool openHistory = false;
    std::string historyFilter;
    int historySel = -1;
    // ---- layout / misc
    float leftW = 360, editorH = 260;
    bool openDriverPopup = false, runAfterConnect = false;
    int startupTab = -1, selectTab = -1, closeId = -1, timeout = 0;
    std::string startupSql, findText, replaceText, filePath, jobError, inspect, paramsText;
    bool showFind = false, showFiles = false, writeSession = false;
    Json lastSession = Json::object();
    double sessionDirtySince = 0;
    bool sessionDirty = false;
    size_t sessionSig = 0;
    // ---- pending work
    std::thread worker;
    std::optional<DbTask> nativeTask;
    std::atomic<bool> running{false}, finished{false}, scriptStop{false};
    std::atomic<int> scriptDone{0};
    int scriptTotal = 0;
    std::function<void()> onDone;
    std::string busyLabel;
    QueryResult jobRes;
    std::vector<HistoryEntry> batchHistory;
    std::string firstMessage;
    std::mutex progressGuard;
    std::vector<Outcome> pending;
    int executingTab = -1;
    bool scripting = false;

    void publish() {
        if (executingTab < 0)
            return;
        std::vector<Outcome> ready;
        {
            std::lock_guard lock(progressGuard);
            ready.swap(pending);
        }
        auto *t = findTab(executingTab);
        for (auto &result : ready) {
            if (batchHistory.empty())
                firstMessage = result.res.message;
            batchHistory.push_back({nowUtc(), connLabel, std::move(result.sql), result.err,
                                    result.err.empty(), result.res.count, result.res.elapsedMs});
            // A closed editor still needs its cursor released by poll().
            if (result.res.more)
                cursorUid = t ? nextResultUid : -1;
            if (t) {
                ResultTab r;
                r.uid = nextResultUid++;
                r.title = (scripting ? std::to_string(batchHistory.size()) + ": " : "") +
                          shortSql(batchHistory.back().sql, 22);
                r.error = std::move(result.err);
                r.res = std::move(result.res);
                t->forceResult = int(t->results.size());
                t->results.push_back(std::move(r));
            }
        }
    }

    // ---- driver installer
    bool installing = false;

    std::string installMsg;
    bool installError = false;
    // ================================================================ setup
    const bool privateSql = env("CARDINAL_PRIVATE_SQL") == "1";
    const std::string sessionFile, windowTitle;

    explicit App(size_t slot = 0)
        : sessionFile(slot ? "session-" + std::to_string(slot + 1) + ".json" : std::string("session.json")),
          windowTitle("main##" + std::to_string(slot)) {
        saved = ConnectionStore::load();
        if (!privateSql)
            history = HistoryStore::load();
        refreshDrivers();
        schemaView.columns = [this](const std::string &n) -> const std::vector<std::string> * {
            for (size_t i = 0; i < tables.size(); ++i)
                if (tables[i].display == n) {
                    if (tables[i].loaded)
                        return &tables[i].colNames;
                    requestColumns(i);
                    return nullptr;
                }
            return nullptr;
        };
        if (!privateSql)
            loadSession();
        if (tabs.empty()) {
            newTab("Script 1");
            tabs[0]->ed.setText(
                "-- Ctrl+Enter: run statement at cursor    F5: run whole script\n"
                "-- Ctrl+Space: autocomplete               Ctrl+/: toggle comment\nSELECT 1;\n");
        }
        sessionSig = signature();
    }

    ~App() {
        if (writeSession)
            try {
                saveSession();
            } catch (const std::exception &e) {
                std::cerr << e.what() << '\n';
            }
        if (running) {
            scriptStop = true;
            db.cancel();
        }
        if (worker.joinable())
            worker.join();
        nativeTask.reset(); // Drain cancellation before destroying result storage.
    }

    void refreshDrivers() { drivers = listDrivers(); }

    void setStatus(const std::string &s, bool err = false) {
        status = s;
        statusErr = err;
    }

    template <class F> void attempt(F fn) {
        try {
            fn();
        } catch (const std::exception &e) {
            setStatus(e.what(), true);
        }
    }

    EditorTab *findTab(int id) {
        for (auto &t : tabs)
            if (t->id == id)
                return t.get();
        return nullptr;
    }

    EditorTab &cur() { return *tabs[size_t(activeTab)]; }

    // ================================================================ session (open tabs survive restarts)
    size_t signature() const {
        size_t h = tabs.size() * 31 + size_t(activeTab);
        for (auto &t : tabs)
            h = h * 1000003 + size_t(t->ed.version()) + std::hash<std::string>()(t->title);
        return h;
    }

    void saveSession() {
        if (privateSql)
            return;
        Json a = Json::array();
        for (auto &t : tabs)
            a.push_back(
                {{"text", t->ed.text()}, {"title", t->title}, {"path", t->path}, {"dirty", t->unsaved()}});
        Json next = {{"active", activeTab}, {"tabs", a}};
        if (next == lastSession)
            return;
        bool conflict = false;
        updateJson(
            sessionFile,
            [&](Json &current) {
                if (current != lastSession) {
                    conflict = true;
                    return;
                }
                current = next;
            },
            Json::object());
        if (conflict) {
            auto path =
                appDataDir() /
                ("recovered-" + std::to_string(nextTabId) + "-" +
                 std::to_string(std::chrono::system_clock::now().time_since_epoch().count()) + ".json");
            atomicWrite(path, [&](auto &f) { f << next.dump(); });
            throw std::runtime_error("Another instance changed session. Recovered to " + path.string());
        }
        lastSession = next;
    }

    void loadSession() {
        lastSession = loadJson(sessionFile, Json::object());
        for (auto &value : lastSession.value("tabs", Json::array())) {
            newTab(value.value("title", ""));
            auto &t = cur();
            t.ed.setText(value.at("text").get<std::string>());
            t.path = value.value("path", "");
            if (!value.value("dirty", true))
                t.savedVersion = t.ed.version();
        }
        if (!tabs.empty()) {
            activeTab = std::clamp(lastSession.value("active", 0), 0, int(tabs.size()) - 1);
            selectTab = cur().id;
        }
    }

    void sessionTick() {
        if (privateSql)
            return;
        size_t sig = signature();
        double now = ImGui::GetTime();
        if (sig != sessionSig) {
            sessionSig = sig;
            sessionDirty = true;
            sessionDirtySince = now;
        }
        if (sessionDirty && now - sessionDirtySince > 2) {
            attempt([&] { saveSession(); });
            sessionDirty = false;
        }
    }

    // ================================================================ tabs
    void newTab(const std::string &title = {}) {
        auto t = std::make_unique<EditorTab>();
        t->id = nextTabId++;
        t->title = title.empty() ? "Script " + std::to_string(t->id) : title;
        tabs.push_back(std::move(t));
        activeTab = int(tabs.size()) - 1;
        if (connected)
            tabs.back()->ed.setDialect(sqltext::dialect(db.dbmsName()));
        tabs.back()->ed.focus();
        selectTab = cur().id;
    }

    void closeTab(int i, bool confirmed = false) {
        auto &t = *tabs.at(i);
        if (std::ranges::any_of(t.results, [](auto &r) { return !r.edits.empty(); })) {
            setStatus("Apply or discard staged edits first", true);
            return;
        }
        if (!confirmed && t.unsaved()) {
            closeId = t.id;
            return;
        }
        tabs.erase(tabs.begin() + i);
        if (tabs.empty())
            newTab();
        activeTab = std::clamp(activeTab > i ? activeTab - 1 : activeTab, 0, int(tabs.size()) - 1);
    }

    // ================================================================ background work
    void runAsync(const char *label, std::function<void()> work, std::function<void()> done) {
        if (running)
            return;
        running = true;
        finished = false;
        busyLabel = label;
        onDone = std::move(done);
        if (worker.joinable())
            worker.join();
        jobError.clear();
        worker = std::thread([this, w = std::move(work)] {
            try {
                w();
            } catch (const std::exception &e) {
                jobError = e.what();
            }
            finished = true;
        });
    }

    bool detachCursor() {
        if (!cursorUid)
            return false;
        if (auto *r = findResult(cursorUid)) {
            r->res.more = false;
            r->res.truncated = true;
        }
        cursorUid = 0;
        return true;
    }

    // A workspace has one ODBC statement. Release it on the worker before reusing the connection.
    void runDatabase(const char *label, std::function<void()> work, std::function<void()> done) {
        if (running)
            return;
        const bool close = detachCursor();
        runAsync(
            label,
            [this, close, work = std::move(work)] {
                if (close)
                    db.close();
                work();
            },
            std::move(done));
    }

    void runStatement(const char *label, DbTask task, std::function<void()> done, bool fetch = false) {
        if (running)
            return;
        const bool close = !fetch && detachCursor();
        if (!db.canPoll()) {
            runAsync(
                label,
                [this, close, job = std::make_shared<DbTask>(std::move(task))] {
                    if (close)
                        db.close();
                    job->run();
                },
                std::move(done));
            return;
        }
        if (close)
            db.close();
        busyLabel = label;
        jobError.clear();
        onDone = std::move(done);
        nativeTask.emplace(std::move(task));
        running = true;
        finished = false;
    }

    void pollStatement() {
        try {
            if (!nativeTask->poll()) {
                if (!db.canPoll()) {
                    // The statement rejected async enablement. Continue the same operation once.
                    auto job = std::make_shared<DbTask>(std::move(*nativeTask));
                    nativeTask.reset();
                    running = false;
                    auto label = busyLabel;
                    runAsync(label.c_str(), [job] { job->run(); }, std::move(onDone));
                }
                return;
            }
        } catch (const std::exception &e) {
            jobError = e.what();
        }
        nativeTask.reset();
        finished = true;
    }

    void stopPaging() {
        if (running || !detachCursor())
            return;
        if (db.canPoll())
            db.close();
        else
            runAsync("Closing cursor", [this] { db.close(); }, {});
    }

    void fetchRows(ResultTab &r, bool all) {
        if (running || !r.res.more || cursorUid != r.uid)
            return;
        const int remaining = cursorLimit - int(r.res.rows.size());
        const int count = all ? remaining : std::min(pageSize, remaining);
        runStatement(
            "Fetching rows", db.fetchTask(jobRes, count),
            [this, count, remaining] {
                if (jobRes.more && count == remaining) {
                    db.close();
                    jobRes.more = false;
                    jobRes.truncated = true;
                }
                auto *target = findResult(cursorUid);
                if (!target) {
                    stopPaging();
                    return;
                }
                auto &data = target->res;
                data.rows.insert(data.rows.end(), std::make_move_iterator(jobRes.rows.begin()),
                                 std::make_move_iterator(jobRes.rows.end()));
                jobRes.rows = std::vector<Row>{};
                data.count = int64_t(data.rows.size());
                data.more = jobRes.more;
                data.truncated = jobRes.truncated;
                if (!data.more)
                    cursorUid = 0;
                for (const auto &warning : jobRes.warnings)
                    data.warnings.push_back(warning);
                if (target->filter.empty() && target->sortColumn < 0 && !target->dirty) {
                    const auto oldSize = target->visible.size();
                    target->visible.resize(data.rows.size());
                    std::iota(target->visible.begin() + oldSize, target->visible.end(), int(oldSize));
                } else
                    target->dirty = true;
                data.message =
                    std::format("{} rows loaded{}", data.count, data.truncated ? " (truncated)" : "");
                setStatus(data.message);
            },
            true);
    }

    void poll() {
        if (nativeTask)
            pollStatement();
        publish();
        if (running && finished) {
            if (worker.joinable())
                worker.join();
            running = false;
            finished = false;
            auto d = std::move(onDone);
            if (!jobError.empty()) {
                setStatus(jobError, true);
                if (busyLabel == "Fetching rows")
                    detachCursor(); // fetch closes the statement on failure, including cancellation
                if (busyLabel == "Connecting")
                    runAfterConnect = false;
                if (busyLabel == "Installing") {
                    installing = false;
                    installError = true;
                    installMsg = jobError;
                }
                if (busyLabel == "Loading columns" && loadingTable < tables.size()) {
                    tables[loadingTable].queued = false;
                    tables[loadingTable].failed = true;
                }
            } else if (d)
                attempt(d);
        }
        if (!running && cursorUid && !findResult(cursorUid))
            stopPaging();
        // Automatic schema lookups must not displace a result the user is still browsing.
        if (!running && !cursorUid && !colQueue.empty() && connected) {
            size_t i = colQueue.front();
            colQueue.pop_front();
            if (i < tables.size() && !tables[i].loaded)
                loadColumns(i);
        }
    }

    // ================================================================ connection / schema
    void connect() {
        std::string cs = trim(connStr);
        if (cs.empty()) {
            setStatus("Enter a connection string first", true);
            return;
        }
        const std::string label = name;
        runAsync(
            "Connecting",
            [this, cs, selected = driver] {
                db.connect(connectionForOpen(cs, selected));
                if (env("CARDINAL_ODBC_ASYNC") != "0")
                    db.enableAsync();
            },
            [this, label] {
                connected = true;
                ++generation;
                for (auto &t : tabs)
                    t->ed.setDialect(sqltext::dialect(db.dbmsName()));
                connLabel = label.empty() ? db.dbmsName() : label;
                setStatus("Connected to " + db.dbmsName());
                if (runAfterConnect) {
                    runAfterConnect = false;
                    runStartup();
                } else
                    refreshSchema();
            });
    }

    void runStartup() {
        auto statements = sqltext::scriptText(startupSql, sqltext::dialect(db.dbmsName()));
        if (statements.empty()) {
            setStatus("No startup SQL", true);
            return;
        }
        startStatements(startupTab, std::move(statements), true);
    }

    void disconnect() {
        for (auto &t : tabs)
            for (auto &r : t->results)
                if (!r.edits.empty()) {
                    setStatus("Apply or discard edits before disconnecting", true);
                    return;
                }
        if (db.manual()) {
            setStatus("Commit or roll back before disconnecting", true);
            return;
        }
        detachCursor();
        db.disconnect();
        connected = false;
        tables.clear();
        schemaView.tables.clear();
        colQueue.clear();
        setStatus("Disconnected");
    }

    void refreshSchema() {
        runStatement(
            "Loading schema",
            db.metadataTask(jobRes, "tables", "", "", 5000, "", {"TABLE_SCHEM", "TABLE_NAME", "TABLE_TYPE"}),
            [this] {
                tables.clear();
                schemaView.tables.clear();
                colQueue.clear();
                if (jobRes.truncated)
                    setStatus("Schema limited to 5000 objects", true);
                {
                    int is = jobRes.indexOf("TABLE_SCHEM"), in = jobRes.indexOf("TABLE_NAME"),
                        it = jobRes.indexOf("TABLE_TYPE");
                    if (in < 0) {
                        setStatus("Metadata lacks TABLE_NAME", true);
                        return;
                    }
                    for (const auto &row : jobRes.rows) {
                        TableNode t;
                        t.name = row[in].value_or("");
                        t.schema = is >= 0 && row[is].has_value() ? row[is].value_or("") : "";
                        t.type = it >= 0 ? row[it].value_or("") : "";
                        t.display = t.schema.empty() ? t.name : t.schema + "." + t.name;
                        schemaView.tables.push_back(t.display);
                        tables.push_back(std::move(t));
                    }
                }
            });
    }

    void showMetadata(const std::string &op, const std::string &schema = {}, const std::string &object = {}) {
        auto done = [this, tabId = cur().id, op] {
            if (auto *tab = findTab(tabId)) {
                ResultTab result;
                result.uid = nextResultUid++;
                result.title = op;
                result.res = std::move(jobRes);
                tab->forceResult = int(tab->results.size());
                tab->results.push_back(std::move(result));
            }
        };
        if (op == "info" || op == "native-sql")
            runDatabase(
                "Inspecting database",
                [this, op, object] { jobRes = op == "info" ? db.connectionInfo() : db.nativeSql(object); },
                done);
        else
            runStatement("Inspecting database", db.metadataTask(jobRes, op, schema, object), done);
    }

    void requestColumns(size_t i) {
        if (!tables[i].failed && !tables[i].loaded && !tables[i].queued) {
            tables[i].queued = true;
            colQueue.push_back(i);
        }
    }

    size_t loadingTable = 0;

    void loadColumns(size_t idx) {
        loadingTable = idx;
        std::string table = tables[idx].name, schema = tables[idx].schema;
        runStatement(
            "Loading columns",
            db.metadataTask(jobRes, "columns", schema, table, 10000, "", {"COLUMN_NAME", "TYPE_NAME"}),
            [this, idx] {
                if (idx >= tables.size())
                    return;
                auto &t = tables[idx];
                t.loaded = true;
                t.failed = false;
                t.queued = false;
                int cn = jobRes.indexOf("COLUMN_NAME"), ct = jobRes.indexOf("TYPE_NAME");
                t.colNames.clear();
                t.colTypes.clear();
                if (cn >= 0)
                    for (const auto &row : jobRes.rows) {
                        t.colNames.push_back(row[cn].value_or(""));
                        if (ct >= 0)
                            t.colTypes.push_back(row[ct].value_or(""));
                    }
                for (auto &tab : tabs)
                    tab->ed.schemaChanged();
            });
    }

    // ================================================================ running statements
    void runCurrent(bool script) {
        if (!connected || running)
            return;
        EditorTab &t = cur();
        auto stmts = t.ed.statementsForRun(script);
        script = script || stmts.size() > 1;
        if (stmts.empty()) {
            setStatus("Nothing to run", true);
            return;
        }
        startStatements(t.id, std::move(stmts), script);
    }

    void startStatements(int tabId, std::vector<std::string> stmts, bool script) {
        if (auto *t = findTab(tabId);
            t && std::ranges::any_of(t->results, [](auto &r) { return !r.edits.empty(); })) {
            setStatus("Apply or discard staged edits first", true);
            return;
        }
        const bool startup = tabId == startupTab && !startupSql.empty();
        Options options;
        options.limit = maxRows;
        options.timeout = timeout;
        if (!startup && !isBlank(paramsText)) {
            if (stmts.size() != 1) {
                setStatus("Bind parameters to one statement", true);
                return;
            }
            options.params = Json::tryParse(paramsText);
            if (!options.params.is_array()) {
                setStatus("Expected a JSON parameter array", true);
                return;
            }
        }
        const bool paged =
            !startup && stmts.size() == 1 && options.limit > pageSize && checkReadOnly(stmts.front()).empty();
        if (paged) {
            cursorLimit = options.limit;
            options.limit = pageSize;
        }
        scriptTotal = int(stmts.size());
        scriptDone = 0;
        scriptStop = false;
        startupSql.clear();
        startupTab = -1;
        executingTab = tabId;
        scripting = script;
        batchHistory.clear();
        firstMessage.clear();
        if (auto *tab = findTab(tabId))
            tab->results.clear();
        runStatement(script ? "Script" : "Running",
                     executeStatements(std::move(stmts), std::move(options), paged, continueOnError),
                     [this, script, startup] {
                         finishStatements(script);
                         if (startup)
                             refreshSchema();
                     });
    }

    DbTask executeStatements(std::vector<std::string> stmts, Options options, bool paged, bool coe) {
        auto slice = std::chrono::steady_clock::now();
        for (auto &q : stmts) {
            if (db.canPoll() && std::chrono::steady_clock::now() - slice >= std::chrono::milliseconds(4)) {
                co_await std::suspend_always{};
                slice = std::chrono::steady_clock::now();
            }
            if (scriptStop)
                break;
            try {
                std::vector<QueryResult> sets;
                auto start = std::chrono::steady_clock::now();
                co_await db.queryTask(q, options, sets, paged);
                if (paged)
                    sets.front().elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                                 std::chrono::steady_clock::now() - start)
                                                 .count();
                std::lock_guard lock(progressGuard);
                for (auto &result : sets)
                    pending.push_back({q, std::move(result), {}});
            } catch (const std::exception &e) {
                std::lock_guard lock(progressGuard);
                pending.push_back({q, {}, e.what()});
                ++scriptDone;
                if (!coe)
                    break;
                continue;
            }
            ++scriptDone;
        }
    }

    void finishStatements(bool script) {
        publish();
        executingTab = -1;
        int64_t totalMs = 0;
        for (const auto &entry : batchHistory)
            totalMs += entry.elapsedMs;
        auto failed = std::ranges::find(batchHistory, false, &HistoryEntry::ok);
        const int total = scriptTotal, done = scriptDone;
        if (failed != batchHistory.end()) {
            auto prefix = script ? std::format("Result {} failed: ", failed - batchHistory.begin() + 1) : "";
            setStatus(prefix + failed->error, true);
        } else if (!script) {
            setStatus(done ? std::format("{} - {} ms", firstMessage, totalMs) : "Cancelled", !done);
        } else if (done < total) {
            setStatus(std::format("Cancelled after {}/{} statements", done, total), true);
        } else {
            setStatus(std::format("Script finished: {} statements in {} ms", done, totalMs));
        }
        if (!privateSql) {
            HistoryStore::append(batchHistory);
            history = HistoryStore::load();
        }
        batchHistory.clear();
    }

    // ================================================================ saved connections
    void saveCurrent() {
        attempt([&] {
            ConnectionStore::upsert({name, trim(connStr), driver});
            saved = ConnectionStore::load();
            selSaved = -1;
            setStatus("Saved " + name);
        });
    }

    void deleteCurrent() {
        if (selSaved >= 0 && selSaved < int(saved.size()))
            attempt([&] {
                ConnectionStore::remove(saved[selSaved].name);
                saved = ConnectionStore::load();
                selSaved = -1;
            });
    }

    // ================================================================ UI
    static void splitter(const char *id, float *v, float minV, float maxV, bool vertical, float other) {
        ImVec2 size = vertical ? ImVec2(6, other) : ImVec2(other, 6);
        ImGui::InvisibleButton(id, size);
        if (ImGui::IsItemHovered() || ImGui::IsItemActive())
            ImGui::SetMouseCursor(vertical ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS);
        if (ImGui::IsItemActive())
            *v += vertical ? ImGui::GetIO().MouseDelta.x : ImGui::GetIO().MouseDelta.y;
        *v = std::clamp(*v, minV, std::max(minV, maxV));
    }

    static void copyError(const std::string &message) {
        if (ImGui::SmallButton("Copy error"))
            ImGui::SetClipboardText(message.c_str());
        ImGui::SameLine();
    }

    bool driverListOpen = false, focusDriver = false;
    int driverHighlight = -1;

    void drawDriverControls() {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Driver");
        ImGui::SameLine();
        if (ImGui::Button("Get drivers..."))
            openDriverPopup = true;

        const float width = ImGui::GetContentRegionAvail().x;
        const auto origin = ImGui::GetCursorScreenPos();
        const bool refocus = focusDriver;
        if (refocus)
            ImGui::SetKeyboardFocusHere();
        focusDriver = false;
        ImGui::SetNextItemWidth(width - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x);
        const bool enter = ImGui::InputTextWithHint("##driver", "pick a driver...", &driver,
                                                    ImGuiInputTextFlags_EnterReturnsTrue |
                                                        ImGuiInputTextFlags_AutoSelectAll);
        const bool active = ImGui::IsItemActive();
        const bool edited = ImGui::IsItemEdited();
        const bool down = active && ImGui::IsKeyPressed(ImGuiKey_DownArrow);
        const bool up = active && ImGui::IsKeyPressed(ImGuiKey_UpArrow);
        if (!driverListOpen)
            ImGui::SetItemTooltip("Type a name or library path. Use Up/Down and Enter to choose a driver.");
        ImGui::SameLine();
        if (ImGui::ArrowButton("##drv", ImGuiDir_Down)) {
            driverListOpen = !driverListOpen;
            focusDriver = driverListOpen;
            driverHighlight = -1;
        } else if ((edited && active) || (!driverListOpen && (down || up))) {
            driverListOpen = true;
            driverHighlight = -1;
        }
        const bool keepOpen = active || focusDriver || refocus || ImGui::IsItemActive();
        if (ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup))
            driverListOpen = false;
        if (!driverListOpen)
            return;

        const std::string needle = lowerCase(trim(driver));
        std::vector<const DriverInfo *> matches;
        for (const auto &d : drivers)
            if (d.installed &&
                (needle.empty() || lowerCase(d.name).contains(needle) || lowerCase(d.path).contains(needle)))
                matches.push_back(&d);
        const int count = int(matches.size());
        if (down)
            driverHighlight = std::min(driverHighlight + 1, count - 1);
        if (up)
            driverHighlight = driverHighlight < 0 ? count - 1 : std::max(0, driverHighlight - 1);
        if (driverHighlight >= count)
            driverHighlight = -1;
        auto choose = [&](const DriverInfo &d) {
            driver = d.path.empty() ? d.name : d.path;
            driverListOpen = false;
        };
        if (enter) {
            if (driverHighlight >= 0)
                choose(*matches[driverHighlight]);
            driverListOpen = false;
            return;
        }

        // A non-focusing window lets the input keep receiving text while the list is visible.
        const auto &style = ImGui::GetStyle();
        const auto *vp = ImGui::GetMainViewport();
        const float below = origin.y + ImGui::GetFrameHeight() + style.ItemSpacing.y;
        const float room = vp->WorkPos.y + vp->WorkSize.y - below;
        const float height = std::min(10, std::max(1, count) + 1) * ImGui::GetTextLineHeightWithSpacing() +
                             2 * style.WindowPadding.y;
        const bool above = room < height && origin.y - vp->WorkPos.y > room;
        const float h = std::min(height, above ? origin.y - vp->WorkPos.y : room);
        ImGui::SetNextWindowPos({origin.x, above ? origin.y - h : below});
        ImGui::SetNextWindowSize({width, h});
        if (ImGui::Begin("##driverSuggestions", nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                             ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                             ImGuiWindowFlags_NoNav)) {
            // Refocusing the field after an arrow click can raise its window above the list.
            ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
            if (!keepOpen && !ImGui::IsWindowHovered() && !ImGui::IsWindowFocused())
                driverListOpen = false;
            if (edited || focusDriver)
                ImGui::SetScrollY(0);
            if (!count)
                ImGui::TextDisabled("No installed matches");
            for (int i = 0; i < count; ++i) {
                const auto &d = *matches[i];
                ImGui::PushID(i);
                if (ImGui::Selectable((d.name + (d.path.empty() ? "" : " (downloaded)")).c_str(),
                                      i == driverHighlight))
                    choose(d);
                if (i == driverHighlight && (down || up))
                    ImGui::SetScrollHereY();
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", (d.path.empty() ? d.name : d.path).c_str());
                ImGui::PopID();
            }
            if (ImGui::Selectable("Use connection string")) {
                driver.clear();
                driverListOpen = false;
            }
        }
        ImGui::End();
    }

    std::string procedureSchema, procedureName;

    void drawOdbcMenu() {
        if (!ImGui::BeginMenu("ODBC", connected && !running))
            return;
        if (ImGui::MenuItem("Connection information"))
            showMetadata("info");
        if (ImGui::MenuItem("Data types"))
            showMetadata("types");
        if (ImGui::MenuItem("Procedures"))
            showMetadata("procedures");
        if (ImGui::BeginMenu("Procedure parameters")) {
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 18);
            ImGui::InputTextWithHint("##schema", "Schema (optional)", &procedureSchema);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 18);
            ImGui::InputTextWithHint("##procedure", "Procedure name", &procedureName);
            if (ImGui::MenuItem("Show parameters", nullptr, false, !isBlank(procedureName)))
                showMetadata("procedure-params", procedureSchema, procedureName);
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Preview native SQL")) {
            auto statements = cur().ed.statementsForRun(false);
            if (statements.size() == 1)
                showMetadata("native-sql", {}, statements.front());
            else
                setStatus("Select one SQL statement to translate", true);
        }
        ImGui::SetItemTooltip("Translate the selection or current statement without executing it.");
        if (ImGui::BeginMenu("Set transaction isolation", !db.manual())) {
            for (std::string level :
                 {"read-uncommitted", "read-committed", "repeatable-read", "serializable"})
                if (ImGui::MenuItem(level.c_str()))
                    runDatabase(
                        "Setting isolation", [this, level] { db.setIsolation(level); },
                        [this, level] { setStatus("Isolation: " + level); });
            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }

    ConnectionForm form;
    std::vector<Row> dataSources;
    std::string sourceError;

    void drawDataSources(std::string &value) {
        ImGui::SameLine();
        if (ImGui::SmallButton("Browse...")) {
            dataSources.clear();
            sourceError.clear();
            try {
                if (std::ranges::any_of(connectionAttributes(connStr), [](const auto &a) {
                        return a.key == "driver" || a.key == "filedsn";
                    }))
                    sourceError = "Remove Driver or FileDSN from the connection string to use a DSN.";
                else
                    dataSources = OdbcConnection::dataSources().rows;
            } catch (const std::exception &e) {
                sourceError = e.what();
            }
            ImGui::OpenPopup("Data sources");
        }
        if (ImGui::BeginPopup("Data sources")) {
            if (!sourceError.empty())
                ImGui::TextColored(kErr, "%s", sourceError.c_str());
            else if (dataSources.empty())
                ImGui::TextDisabled("No registered data sources found.");
            for (const auto &row : dataSources) {
                if (row[0] && ImGui::Selectable(row[0]->c_str(), value == *row[0]))
                    value = *row[0];
                if (row[1])
                    ImGui::SetItemTooltip("%s", row[1]->c_str());
            }
            ImGui::EndPopup();
        }
    }

    void drawConnectionForm() {
        const bool reference = trim(connStr).starts_with("env:");
        ImGui::BeginDisabled(reference);
        if (ImGui::Button("Connection setup...", ImVec2(-FLT_MIN, 0))) {
            form.load(connStr, driver, drivers);
            ImGui::OpenPopup("Connection setup");
        }
        ImGui::EndDisabled();
        if (reference && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Edit the environment variable to change this connection.");
        const auto area = ImGui::GetMainViewport()->WorkSize;
        const float line = ImGui::GetFrameHeightWithSpacing();
        ImGui::SetNextWindowSize({std::min(area.x * .92f, ImGui::GetFontSize() * 32),
                                  std::min(area.y * .9f, line * (5 + 1.9f * form.fields.size()))});
        if (!ImGui::BeginPopupModal("Connection setup", nullptr,
                                    ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar))
            return;
        if (ImGui::BeginChild("fields", {0, -line})) {
            for (auto &field : form.fields) {
                ImGui::TextUnformatted(field.label.c_str());
                if (field.key == "DSN")
                    drawDataSources(field.value);
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::InputTextWithHint(
                    ("##" + field.key).c_str(), field.hint.c_str(), &field.value,
                    ConnectionForm::canonical(field.key) == "pwd" ? ImGuiInputTextFlags_Password : 0);
            }
            if (!form.tmpl.empty())
                ImGui::TextWrapped("Leave all fields empty to apply the driver template.");
            if (form.lookup("pwd"))
                ImGui::TextWrapped("Apply shows the password. To save, use env:CARDINAL_DB_NAME as the "
                                   "entire connection string.");
        }
        ImGui::EndChild();
        const bool apply = ImGui::Button("Apply", ImVec2(ImGui::GetFontSize() * 8, 0));
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape) || apply) {
            if (apply)
                connStr = form.apply(connStr);
            form = {};
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    static void pushGreenButtonColors() {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.06f, 0.48f, 0.32f, 1));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.07f, 0.57f, 0.38f, 1));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.04f, 0.38f, 0.24f, 1));
    }

    void drawConnectionActions() {
        if (ImGui::Button("Save"))
            saveCurrent();
        ImGui::SameLine();
        if (ImGui::Button("Delete"))
            deleteCurrent();

        // Reserve room for the longer label so the button stays put when connecting.
        const auto &style = ImGui::GetStyle();
        const float minimum =
            ImGui::CalcTextSize("Disconnect").x + 2 * style.FramePadding.x + ImGui::GetFontSize();
        const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        if (ImGui::GetItemRectMax().x + style.ItemSpacing.x + minimum <= right)
            ImGui::SameLine();
        ImGui::BeginDisabled(running);
        if (connected) {
            ImGui::PushStyleColor(ImGuiCol_Button, cardinalRed);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(198, 0, 30, 255));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, IM_COL32(159, 0, 24, 255));
        } else
            pushGreenButtonColors();
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32_WHITE);
        const bool pressed = ImGui::Button(connected ? "Disconnect" : "Connect", ImVec2(-FLT_MIN, 0));
        ImGui::PopStyleColor(4);
        ImGui::EndDisabled();
        if (pressed) {
            if (connected)
                disconnect();
            else
                connect();
        }
    }

    void drawLeft() {
        const bool busy = running;
        ImGui::TextUnformatted("Saved connections");
        if (ImGui::BeginChild("saved", ImVec2(0, 100), ImGuiChildFlags_Borders)) {
            for (int i = 0; i < int(saved.size()); ++i)
                if (ImGui::Selectable(saved[i].name.c_str(), selSaved == i)) {
                    selSaved = i;
                    name = saved[i].name;
                    connStr = saved[i].connectionString;
                    driver = saved[i].driver;
                }
        }
        ImGui::EndChild();
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##name", "Connection name", &name);
        drawDriverControls();
        drawConnectionForm();
        ImGui::TextUnformatted("Connection string");
        const float height = std::ceil(5 * ImGui::GetTextLineHeight() + 2 * ImGui::GetStyle().FramePadding.y);
        ImGui::InputTextMultiline("##cs", &connStr, ImVec2(-FLT_MIN, height), ImGuiInputTextFlags_WordWrap);
        drawConnectionActions();
        if (connected) {
            ImGui::TextWrapped("Connected: %s", connLabel.c_str());
            ImGui::BeginDisabled(running);
            auto tx = [&](std::string op) {
                runDatabase(
                    "Transaction", [this, op] { db.control(op); }, [this, op] { setStatus(op + " OK"); });
            };
            if (!db.manual()) {
                if (ImGui::Button("Begin transaction"))
                    tx("begin");
                ImGui::SameLine();
                ImGui::TextUnformatted("Autocommit");
            } else {
                if (ImGui::Button("Commit"))
                    tx("commit");
                ImGui::SameLine();
                if (ImGui::Button("Rollback"))
                    tx("rollback");
                ImGui::TextColored(kErr, "Manual transaction open");
            }
            ImGui::EndDisabled();
        }
        ImGui::Separator();
        ImGui::TextUnformatted("Schema");
        ImGui::SameLine();
        ImGui::BeginDisabled(!connected || busy);
        if (ImGui::SmallButton("Refresh"))
            refreshSchema();
        ImGui::EndDisabled();
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##filter", "filter tables", &tableFilter);
        ImGui::TextColored(kDim, "double-click for SELECT");
        if (ImGui::BeginChild("schema", ImVec2(0, 0), ImGuiChildFlags_Borders)) {
            const std::string flt = lowerCase(tableFilter);
            for (size_t i = 0; i < tables.size(); ++i) {
                auto &t = tables[i];
                if (!flt.empty() && !lowerCase(t.display).contains(flt))
                    continue;
                ImGui::PushID(int(i));
                bool open = ImGui::TreeNodeEx(t.display.c_str(), ImGuiTreeNodeFlags_OpenOnArrow |
                                                                     ImGuiTreeNodeFlags_SpanAvailWidth);
                if (!running && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0))
                    showTable(t);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", t.type.c_str());
                if (ImGui::BeginPopupContextItem("table-actions")) {
                    ImGui::BeginDisabled(running);
                    if (ImGui::MenuItem("Open editable table"))
                        showTable(t);
                    for (const char *op : {"columns", "keys", "indexes", "foreign-keys", "references",
                                           "privileges", "column-privileges"})
                        if (ImGui::MenuItem(op))
                            showMetadata(op, t.schema, t.name);
                    if (ImGui::MenuItem("Reload columns")) {
                        t.loaded = false;
                        t.failed = false;
                        t.queued = false;
                        requestColumns(i);
                    }
                    ImGui::EndDisabled();
                    if (t.loaded && !t.colNames.empty()) {
                        std::string target = db.quoteQualified(t.schema, t.name);
                        std::string cols, markers, sets;
                        for (auto &col : t.colNames) {
                            if (!cols.empty()) {
                                cols += ", ";
                                markers += ", ";
                                sets += ", ";
                            }
                            cols += db.quote(col);
                            markers += "?";
                            sets += db.quote(col) + " = ?";
                        }
                        if (ImGui::MenuItem("Insert SELECT template"))
                            cur().ed.insertAtCursor("SELECT " + cols + " FROM " + target + ";\n");
                        if (ImGui::MenuItem("Insert INSERT template"))
                            cur().ed.insertAtCursor("INSERT INTO " + target + " (" + cols + ") VALUES (" +
                                                    markers + ");\n");
                        if (ImGui::MenuItem("Insert UPDATE template"))
                            cur().ed.insertAtCursor("UPDATE " + target + " SET " + sets + " WHERE 1=0;\n");
                        if (ImGui::MenuItem("Insert DELETE template"))
                            cur().ed.insertAtCursor("DELETE FROM " + target + " WHERE 1=0;\n");
                    }
                    ImGui::EndPopup();
                }
                if (open) {
                    if (!t.loaded && !t.failed)
                        requestColumns(i);
                    if (t.failed)
                        ImGui::TextColored(kErr, "Column load failed. Right-click to retry.");
                    if (t.queued)
                        ImGui::TextDisabled(cursorUid ? "Waiting for result cursor..."
                                                      : "Loading columns...");
                    for (size_t c = 0; c < t.colNames.size(); ++c) {
                        ImGui::TextUnformatted(t.colNames[c].c_str());
                        if (c < t.colTypes.size()) {
                            ImGui::SameLine();
                            ImGui::TextColored(kDim, "%s", t.colTypes[c].c_str());
                        }
                    }
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
    }

    void drawEditorTabs() {
        if (!ImGui::BeginTabBar("edtabs", ImGuiTabBarFlags_Reorderable |
                                              ImGuiTabBarFlags_FittingPolicyScroll |
                                              ImGuiTabBarFlags_AutoSelectNewTabs))
            return;
        int closeIdx = -1;
        for (int i = 0; i < int(tabs.size()); ++i) {
            auto &t = *tabs[size_t(i)];
            bool open = true;
            std::string label = t.title + "###tab" + std::to_string(t.id);
            if (t.unsaved())
                label = "* " + label;
            if (ImGui::BeginTabItem(label.c_str(), &open,
                                    selectTab == t.id ? ImGuiTabItemFlags_SetSelected : 0)) {
                activeTab = i;
                ImGui::EndTabItem();
            }
            if (selectTab == t.id)
                selectTab = -1;
            if (ImGui::BeginPopupContextItem()) {
                if (ImGui::MenuItem("Rename")) {
                    renameTab = i;
                    renameBuf = t.title;
                    openRename = true;
                }
                if (ImGui::MenuItem("Duplicate")) {
                    std::string txt = t.ed.text(), title = t.title + " copy";
                    newTab(title);
                    cur().ed.setText(txt);
                }
                if (ImGui::MenuItem("Close"))
                    closeIdx = i;
                ImGui::EndPopup();
            }
            if (!open)
                closeIdx = i;
        }
        if (ImGui::TabItemButton("+", ImGuiTabItemFlags_Trailing | ImGuiTabItemFlags_NoTooltip))
            newTab();
        ImGui::EndTabBar();
        if (closeIdx >= 0)
            closeTab(closeIdx);
    }

    bool openInspect = false, showOptions = false;
    int gotoLine = 1;

    void drawTools() {
        if (ImGui::Button("Files")) {
            showFiles = !showFiles;
            filePath = cur().path;
        }
        ImGui::SameLine();
        if (ImGui::Button("Find"))
            showFind = !showFind;
        ImGui::SameLine();
        if (ImGui::Button("Parameters / timeout"))
            showOptions = !showOptions;
        if (showFiles) {
            ImGui::SetNextItemWidth(340);
            ImGui::InputTextWithHint("##path", "Path to SQL file", &filePath);
            ImGui::SameLine();
            if (ImGui::Button("Open"))
                attempt([&] {
                    auto sql = readFile(filePath);
                    newTab(fs::path(filePath).filename().string());
                    auto &t = cur();
                    t.path = filePath;
                    t.ed.setText(sql);
                    t.savedVersion = t.ed.version();
                });
            ImGui::SameLine();
            if (ImGui::Button("Save as"))
                attempt([&] {
                    auto &t = cur();
                    atomicWrite(filePath, [&](auto &f) { f << t.ed.text(); });
                    t.path = filePath;
                    t.title = fs::path(filePath).filename().string();
                    t.savedVersion = t.ed.version();
                    setStatus("Saved " + filePath);
                    sessionDirty = true;
                });
        }
        if (showFind) {
            ImGui::SetNextItemWidth(150);
            ImGui::InputTextWithHint("##needle", "Find", &findText);
            ImGui::SameLine();
            if (ImGui::Button("Next") && !cur().ed.findNext(findText))
                setStatus("No match");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(120);
            ImGui::InputTextWithHint("##replacement", "Replacement", &replaceText);
            ImGui::SameLine();
            if (ImGui::Button("Replace all"))
                cur().ed.replaceAll(findText, replaceText);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(60);
            ImGui::InputInt("##line", &gotoLine, 0);
            ImGui::SameLine();
            if (ImGui::Button("Go"))
                cur().ed.goToLine(gotoLine);
        }
        if (showOptions) {
            ImGui::SetNextItemWidth(300);
            ImGui::InputTextWithHint("##params", "JSON array for ? placeholders", &paramsText);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(80);
            ImGui::InputInt("Timeout (seconds)", &timeout, 0);
            timeout = std::clamp(timeout, 0, 86400);
        }
    }

    bool confirmExit = false, exitNow = false;
    int generation = 0, editUid = 0, editRow = 0, editCol = 0;
    std::string editValue;
    bool editNull = false, editDialog = false;
    std::shared_ptr<QueryResult> baseline = std::make_shared<QueryResult>();

    ResultTab *findResult(int uid) {
        for (auto &t : tabs)
            for (auto &r : t->results)
                if (r.uid == uid)
                    return &r;
        return nullptr;
    }

    void showTable(const TableNode &table) {
        auto view = std::make_shared<TableView>();
        auto tabId = cur().id;
        runStatement("Loading table",
                     readTableTask(db, table.schema, table.name, jobRes, maxRows, generation, *view),
                     [this, view, tabId, schema = table.schema, name = table.name] {
                         if (auto *t = findTab(tabId)) {
                             ResultTab r;
                             r.uid = nextResultUid++;
                             r.title = view->target;
                             r.view = *view;
                             r.res = std::move(jobRes);
                             t->forceResult = int(t->results.size());
                             const int uid = r.uid;
                             t->results.push_back(std::move(r));
                             // Display the rows while the driver looks up the key. An empty key keeps them
                             // read-only.
                             runStatement("Checking primary key",
                                          db.metadataTask(jobRes, "keys", schema, name), [this, uid] {
                                              if (auto *result = findResult(uid))
                                                  result->view.keys = tableKeys(jobRes, result->res);
                                          });
                         }
                     });
    }

    void drawEditDialog() {
        if (editDialog) {
            ImGui::OpenPopup("Stage cell");
            editDialog = false;
        }
        if (ImGui::BeginPopupModal("Stage cell", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            auto *r = findResult(editUid);
            if (r) {
                ImGui::Text("%s / %s", r->view.target.c_str(), r->res.columns[editCol].c_str());
                ImGui::Checkbox("SQL NULL", &editNull);
                ImGui::InputTextMultiline("##edit", &editValue, ImVec2(440, 120));
                if (ImGui::Button("Stage change")) {
                    Cell v = editNull ? Cell() : Cell(editValue);
                    if (v == r->res.rows[editRow][editCol])
                        r->edits.erase({editRow, editCol});
                    else
                        r->edits[{editRow, editCol}] = v;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
            }
            if (ImGui::Button("Cancel"))
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }

    void gridActions(ResultTab &r) {
        if (ImGui::Button("Snapshot")) {
            *baseline = r.res;
            setStatus("Comparison snapshot saved in memory");
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(running || baseline->columns.empty());
        if (ImGui::Button("Compare to snapshot")) {
            auto tabId = cur().id;
            runAsync(
                "Comparing", [this, a = *baseline, b = r.res] { jobRes = compareResults(a, b); },
                [this, tabId] {
                    if (auto *t = findTab(tabId)) {
                        ResultTab diff;
                        diff.uid = nextResultUid++;
                        diff.title = jobRes.message;
                        diff.res = std::move(jobRes);
                        t->forceResult = int(t->results.size());
                        t->results.push_back(std::move(diff));
                    }
                });
        }
        ImGui::EndDisabled();
        if (r.edits.empty())
            return;
        ImGui::SameLine();
        ImGui::TextColored(kErr, "%zu staged", r.edits.size());
        ImGui::SameLine();
        ImGui::BeginDisabled(running || db.manual() || !connected || generation != r.view.generation);
        if (ImGui::Button("Apply and commit"))
            attempt([&] {
                std::vector<Change> changes;
                for (auto &[pos, v] : r.edits)
                    changes.push_back(r.view.update(db, r.res, pos.first, pos.second, v));
                runDatabase(
                    "Saving edits", [this, changes] { applyChanges(db, changes); },
                    [this, uid = r.uid] {
                        if (auto *tab = findResult(uid)) {
                            for (auto &[p, v] : tab->edits)
                                tab->res.rows[p.first][p.second] = v;
                            tab->edits.clear();
                            tab->dirty = true;
                        }
                        setStatus("Changes committed. Reload to see driver conversions and triggers.");
                    });
            });
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(running);
        if (ImGui::Button("Discard edits"))
            r.edits.clear();
        ImGui::EndDisabled();
    }

    void drawDialogs() {
        drawEditDialog();
        if (confirmExit) {
            ImGui::OpenPopup("Pending changes");
            confirmExit = false;
        }
        if (ImGui::BeginPopupModal("Pending changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted(
                "Closing discards staged edits and rolls back open transactions in all workspaces.");
            if (privateSql)
                ImGui::TextUnformatted("Private SQL mode also discards unsaved tabs.");
            if (ImGui::Button("Keep working"))
                ImGui::CloseCurrentPopup();
            ImGui::SameLine();
            if (ImGui::Button("Discard and exit")) {
                exitNow = true;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        if (closeId != -1 && !ImGui::IsPopupOpen("Discard changes?"))
            ImGui::OpenPopup("Discard changes?");
        if (ImGui::BeginPopupModal("Discard changes?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            if (auto *t = findTab(closeId))
                ImGui::Text("Close %s without saving?", t->title.c_str());
            if (ImGui::Button("Keep editing")) {
                closeId = -1;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Discard")) {
                for (int i = 0; i < int(tabs.size()); ++i)
                    if (tabs[i]->id == closeId) {
                        closeTab(i, true);
                        break;
                    }
                closeId = -1;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        if (openInspect) {
            ImGui::OpenPopup("Value");
            openInspect = false;
        }
        if (ImGui::BeginPopupModal("Value", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::InputTextMultiline("##inspect", &inspect, ImVec2(580, 320), ImGuiInputTextFlags_ReadOnly);
            if (ImGui::Button("Copy"))
                ImGui::SetClipboardText(inspect.c_str());
            ImGui::SameLine();
            if (ImGui::Button("Close"))
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }

    void drawEditor() {
        EditorTab &t = cur();
        const bool ctrl = ImGui::GetIO().KeyCtrl;
        const bool anyPopup = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
        if (!anyPopup && !ImGui::GetIO().WantTextInput) {
            if (ctrl && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
                         ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)))
                runCurrent(false);
            if (ImGui::IsKeyPressed(ImGuiKey_F5, false))
                runCurrent(true);
            if (ctrl && ImGui::IsKeyPressed(ImGuiKey_T, false))
                newTab();
            if (ctrl && ImGui::IsKeyPressed(ImGuiKey_W, false)) {
                closeTab(activeTab);
                return;
            }
            if (ctrl && ImGui::IsKeyPressed(ImGuiKey_F, false))
                showFind = true;
            if (ctrl && (ImGui::IsKeyPressed(ImGuiKey_O, false) || ImGui::IsKeyPressed(ImGuiKey_S, false))) {
                filePath = cur().path;
                showFiles = true;
            }
            if (ctrl && ImGui::IsKeyPressed(ImGuiKey_H, false))
                openHistory = true;
        }
        const bool canRun = connected && !running;
        ImGui::BeginDisabled(!canRun);
        pushGreenButtonColors();
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32_WHITE);
        if (ImGui::Button("Run", ImVec2(ImGui::GetFontSize() * 6, 0)))
            runCurrent(true);
        ImGui::PopStyleColor(4);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(
                "Run / F5: selection or entire script\nCtrl+Enter: selection or current statement");
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(
            !(running && (busyLabel == "Running" || busyLabel == "Script" || busyLabel == "Fetching rows")));
        if (ImGui::Button("Cancel")) {
            scriptStop = true;
            db.cancel();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::Checkbox("keep going on error", &continueOnError);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(80);
        ImGui::InputInt("max rows", &maxRows, 0);
        ImGui::SetItemTooltip("Above %d, single read-only queries load in pages of %d rows.", pageSize,
                              pageSize);
        maxRows = std::clamp(maxRows, 1, 1000000);
        ImGui::SameLine();
        if (ImGui::Button("History (Ctrl+H)"))
            openHistory = true;
        ImGui::SameLine();
        ImGui::TextColored(kDim, "Ln %d, Col %d", t.ed.cursorLine(), t.ed.cursorColumn());
        drawTools();
        drawEditorTabs();
        EditorTab &at = cur();
        at.ed.draw(("##editor" + std::to_string(at.id)).c_str(), ImVec2(-FLT_MIN, -FLT_MIN), schemaView);
    }

    void drawGrid(ResultTab &r) {
        const QueryResult &res = r.res;
        const int nc = res.columns.size(), nr = res.rows.size();
        if (!r.error.empty()) {
            copyError(r.error);
            ImGui::TextColored(kErr, "Error");
            ImGui::TextWrapped("%s", r.error.c_str());
            return;
        }
        if (nc == 0) {
            ImGui::TextColored(kOk, "%s", res.message.c_str());
            return;
        }
        const ImGuiTableFlags flags = ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY |
                                      ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders |
                                      ImGuiTableFlags_Resizable | ImGuiTableFlags_Reorderable |
                                      ImGuiTableFlags_Hideable | ImGuiTableFlags_SizingFixedFit |
                                      ImGuiTableFlags_Sortable | ImGuiTableFlags_SortTristate;
        ImGui::PushID(r.uid);
        if (nc > 512) {
            ImGui::TextUnformatted("Too many columns for the grid. Export to view all.");
            ImGui::PopID();
            return;
        }
        // At ImGui's 512-column limit, share the first cell with the number.
        const int gutter = nc < 512 ? 1 : 0;
        if (ImGui::BeginTable("result", nc + gutter, flags, ImVec2(-FLT_MIN, -FLT_MIN))) {
            ImGui::TableSetupScrollFreeze(1, 1);
            if (gutter)
                ImGui::TableSetupColumn("#",
                                        ImGuiTableColumnFlags_NoSort | ImGuiTableColumnFlags_NoHide |
                                            ImGuiTableColumnFlags_NoReorder | ImGuiTableColumnFlags_NoResize |
                                            ImGuiTableColumnFlags_WidthFixed,
                                        ImGui::CalcTextSize(std::to_string(nr).c_str()).x +
                                            ImGui::GetStyle().FramePadding.x * 2);
            for (int c = 0; c < nc; ++c)
                ImGui::TableSetupColumn(res.columns[c].c_str());
            ImGui::TableHeadersRow();
            if (auto *specs = ImGui::TableGetSortSpecs(); specs && specs->SpecsDirty) {
                r.sortColumn = specs->SpecsCount ? specs->Specs[0].ColumnIndex - gutter : -1;
                r.descending =
                    specs->SpecsCount && specs->Specs[0].SortDirection == ImGuiSortDirection_Descending;
                r.dirty = true;
                specs->SpecsDirty = false;
            }
            if (r.dirty)
                r.rebuildVisible();
            int jump = -1;
            if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_G, false) &&
                !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup)) {
                if (r.visible.empty())
                    setStatus("No visible rows");
                else {
                    r.gotoRow = r.anchor + 1;
                    if (r.gotoRow < 1)
                        r.gotoRow = 1;
                    ImGui::OpenPopup("Go to row");
                }
            }
            if (ImGui::BeginPopupModal("Go to row", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
                ImGui::Text("Row (1 to %zu)", r.visible.size());
                if (ImGui::IsWindowAppearing())
                    ImGui::SetKeyboardFocusHere();
                ImGui::InputInt("##row", &r.gotoRow, 0, 0, ImGuiInputTextFlags_AutoSelectAll);
                const bool enter = ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
                                   ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
                bool valid = r.gotoRow > 0 && r.gotoRow <= int(r.visible.size());
                ImGui::BeginDisabled(!valid);
                if ((ImGui::Button("Go") || enter) && valid) {
                    jump = r.anchor = r.gotoRow - 1;
                    r.selected = {r.visible[jump]};
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape))
                    ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
            bool nearEnd = false;
            ImGuiListClipper clip;
            clip.Begin(int(r.visible.size()));
            if (jump >= 0)
                clip.IncludeItemByIndex(jump);
            while (clip.Step()) {
                nearEnd = nearEnd || clip.DisplayEnd >= nr - 50;
                for (int pos = clip.DisplayStart; pos < clip.DisplayEnd; ++pos) {
                    int row = r.visible[pos];
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextColored(r.selected.contains(row) ? ImGui::GetStyleColorVec4(ImGuiCol_Text)
                                                                : kDim,
                                       "%d", pos + 1);
                    if (pos == jump)
                        ImGui::SetScrollHereY(.5f);
                    if (!gutter)
                        ImGui::SameLine();
                    for (int c = 0; c < nc; ++c) {
                        if (c + gutter && !ImGui::TableSetColumnIndex(c + gutter))
                            continue;
                        auto change = r.edits.find({row, c});
                        bool staged = change != r.edits.end();
                        const Cell &v = staged ? change->second : res.rows[row][c];
                        if (staged)
                            ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg,
                                                   lightTheme() ? IM_COL32(255, 215, 120, 220)
                                                                : IM_COL32(136, 91, 5, 220));
                        std::string text = v ? v->substr(0, 500) : "NULL";
                        for (char &ch : text)
                            if (ch == '\n' || ch == '\r' || ch == '\t')
                                ch = ' ';
                        ImGui::PushID(row * nc + c);
                        if (!v.has_value())
                            ImGui::PushStyleColor(ImGuiCol_Text, kDim);
                        if (ImGui::Selectable(text.c_str(), r.selected.contains(row))) {
                            auto &io = ImGui::GetIO();
                            if (!io.KeyCtrl)
                                r.selected.clear();
                            if (io.KeyShift && r.anchor >= 0) {
                                for (int i = std::min(pos, r.anchor); i <= std::max(pos, r.anchor); ++i)
                                    r.selected.insert(r.visible[i]);
                            } else {
                                if (!r.selected.erase(row))
                                    r.selected.insert(row);
                                r.anchor = pos;
                            }
                        }
                        if (!v.has_value())
                            ImGui::PopStyleColor();
                        if (ImGui::BeginPopupContextItem("cell")) {
                            if (!running && connected && generation == r.view.generation &&
                                r.view.editable(c, res) && ImGui::MenuItem("Edit value")) {
                                editUid = r.uid;
                                editRow = row;
                                editCol = c;
                                editValue = v.value_or("");
                                editNull = !v;
                                editDialog = true;
                            }
                            if (ImGui::MenuItem("Copy cell"))
                                ImGui::SetClipboardText(v ? v->c_str() : "");
                            if (ImGui::MenuItem("Copy row (TSV)"))
                                ImGui::SetClipboardText(delimited(res.rows[row], false).c_str());
                            if (ImGui::MenuItem("Copy row (JSON)"))
                                ImGui::SetClipboardText(rowJson(res, res.rows[row], true).dump().c_str());
                            if (ImGui::MenuItem("Inspect")) {
                                inspect = v.value_or("NULL");
                                openInspect = true;
                            }
                            ImGui::EndPopup();
                        }
                        ImGui::PopID();
                    }
                }
            }
            ImGui::EndTable();
            if (nearEnd && r.res.more && r.filter.empty() && r.sortColumn < 0)
                fetchRows(r, false);
        }
        ImGui::PopID();
    }

    void drawResults() {
        EditorTab &t = cur();
        // header line: counts + export
        int shown = -1;
        int &active = t.activeResult;
        if (t.results.empty()) {
            ImGui::TextColored(
                kDim, "Run or F5 executes the selection or script. Ctrl+Enter runs the current statement.");
            return;
        }
        active = std::clamp(active, 0, int(t.results.size()) - 1);
        if (ImGui::BeginTabBar("restabs", ImGuiTabBarFlags_FittingPolicyScroll)) {
            int closeRes = -1;
            for (int i = 0; i < int(t.results.size()); ++i) {
                bool open = true;
                std::string label =
                    t.results[size_t(i)].title + "###r" + std::to_string(t.results[size_t(i)].uid);
                ImGuiTabItemFlags fl = t.forceResult == i ? ImGuiTabItemFlags_SetSelected : 0;
                if (ImGui::BeginTabItem(label.c_str(), &open, fl)) {
                    shown = i;
                    ImGui::EndTabItem();
                }
                if (!open)
                    closeRes = i;
            }
            ImGui::EndTabBar();
            t.forceResult = -1;
            if (closeRes >= 0) {
                if (!t.results[closeRes].edits.empty())
                    setStatus("Apply or discard staged changes first", true);
                else
                    t.results.erase(t.results.begin() + closeRes);
                return;
            }
        }
        if (shown < 0)
            shown = active;
        active = shown;
        ResultTab &r = t.results[size_t(shown)];
        const int nr = r.res.rows.size();
        if (r.error.empty() && !r.res.columns.empty())
            ImGui::Text("%d %s%s", nr, r.res.more ? "loaded" : "row(s)",
                        r.res.truncated ? " (truncated)" : "");
        else
            ImGui::TextUnformatted(" ");
        if (r.res.more) {
            ImGui::SameLine();
            ImGui::BeginDisabled(running);
            if (ImGui::SmallButton("Load more"))
                fetchRows(r, false);
            ImGui::SameLine();
            if (ImGui::SmallButton("Load all"))
                fetchRows(r, true);
            ImGui::SetItemTooltip("Load up to %d rows. Sort, filter and export use loaded rows.",
                                  cursorLimit);
            ImGui::SameLine();
            if (ImGui::SmallButton("Stop"))
                stopPaging();
            ImGui::SetItemTooltip("Keep loaded rows and release the cursor for schema requests.");
            ImGui::EndDisabled();
        }
        if (ImGui::GetItemRectMax().x + 330 < ImGui::GetWindowPos().x + ImGui::GetWindowWidth())
            ImGui::SameLine(ImGui::GetContentRegionAvail().x - 330);
        ImGui::SetNextItemWidth(170);
        ImGui::InputText("##export", &exportPath);
        ImGui::SameLine();
        ImGui::BeginDisabled(r.res.columns.empty() || running);
        if (ImGui::Button("Export loaded")) {
            auto path = exportPath;
            auto result = std::make_shared<QueryResult>(r.res);
            runAsync(
                "Exporting",
                [path, result] {
                    auto fmt = path.ends_with(".jsonl") ? "jsonl" : path.ends_with(".tsv") ? "tsv" : "csv";
                    atomicWrite(path, [&](auto &out) {
                        writeRow(out, *result, nullptr, fmt);
                        for (auto &row : result->rows)
                            writeRow(out, *result, &row, fmt);
                    });
                },
                [this, path, nr] { setStatus("Exported " + std::to_string(nr) + " rows to " + path); });
        }
        ImGui::EndDisabled();
        if (!r.res.columns.empty()) {
            ImGui::SetNextItemWidth(200);
            if (ImGui::InputTextWithHint("##gridfilter", "Filter loaded rows", &r.filter))
                r.dirty = true;
            ImGui::SameLine();
            if (ImGui::Button("Copy TSV with header")) {
                std::string data = delimited(Row(r.res.columns.begin(), r.res.columns.end()), false);
                for (int i : r.visible)
                    if (r.selected.empty() || r.selected.contains(i))
                        data += "\n" + delimited(r.res.rows[i], false);
                ImGui::SetClipboardText(data.c_str());
            }
            ImGui::SameLine();
            ImGui::Text("%zu selected", r.selected.size());
            if (!r.res.warnings.empty()) {
                ImGui::SameLine();
                if (ImGui::Button("Warnings")) {
                    inspect = r.res.warnings.dump(2);
                    openInspect = true;
                }
            }
        }
        if (!r.res.columns.empty())
            gridActions(r);
        if (r.title == "foreign-keys" || r.title == "references") {
            ImGui::SameLine();
            ImGui::Checkbox("Diagram", &r.diagram);
        }
        if (r.diagram)
            drawRelations(r.res);
        else
            drawGrid(r);
    }

    void drawHistoryPopup() {
        if (openHistory && privateSql) {
            openHistory = false;
            setStatus("History disabled by CARDINAL_PRIVATE_SQL");
            return;
        }
        if (openHistory) {
            ImGui::OpenPopup("Query history");
            openHistory = false;
            attempt([&] { history = HistoryStore::load(); });
            historySel = -1;
        }
        ImGui::SetNextWindowSize(ImVec2(860, 560), ImGuiCond_Appearing);
        if (!ImGui::BeginPopupModal("Query history", nullptr))
            return;
        ImGui::SetNextItemWidth(400);
        ImGui::InputTextWithHint("##hf", "filter (text in SQL or connection)", &historyFilter);
        ImGui::SameLine();
        if (ImGui::Button("Clear all"))
            attempt([&] {
                HistoryStore::clear();
                history.clear();
                historySel = -1;
            });
        const std::string flt = lowerCase(historyFilter);
        if (ImGui::BeginChild("hlist", ImVec2(0, -190), ImGuiChildFlags_Borders)) {
            for (int i = int(history.size()) - 1; i >= 0; --i) {
                const HistoryEntry &h = history[i];
                if (!flt.empty() && !lowerCase(h.sql).contains(flt) && !lowerCase(h.connection).contains(flt))
                    continue;
                std::string t = h.time.substr(0, 19);
                for (char &c : t)
                    if (c == 'T')
                        c = ' ';
                std::string line =
                    t + (h.ok ? "  ok   " : "  ERR  ") + h.connection + "  |  " + shortSql(h.sql, 90);
                ImGui::PushID(i);
                if (!h.ok)
                    ImGui::PushStyleColor(ImGuiCol_Text, kErr);
                if (ImGui::Selectable(line.c_str(), historySel == i, ImGuiSelectableFlags_AllowDoubleClick)) {
                    historySel = i;
                    if (ImGui::IsMouseDoubleClicked(0)) {
                        cur().ed.insertAtCursor(h.sql + ";\n");
                        ImGui::CloseCurrentPopup();
                    }
                }
                if (!h.ok)
                    ImGui::PopStyleColor();
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
        if (historySel >= 0 && historySel < int(history.size())) {
            const HistoryEntry &h = history[historySel];
            std::string sql = h.sql;
            ImGui::InputTextMultiline("##hprev", &sql, ImVec2(-FLT_MIN, 100), ImGuiInputTextFlags_ReadOnly);
            if (h.ok)
                ImGui::TextColored(kDim, "%lld row(s) in %lld ms", (long long)h.rows, (long long)h.elapsedMs);
            else {
                copyError(h.error);
                ImGui::TextColored(kErr, "%s", h.error.substr(0, 300).c_str());
            }
            if (ImGui::Button("Insert at cursor")) {
                cur().ed.insertAtCursor(sql + ";\n");
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Open in new tab")) {
                newTab();
                cur().ed.setText(sql + ";\n");
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
        } else {
            ImGui::Dummy(ImVec2(0, 100));
            ImGui::TextColored(kDim, "Select an entry. Double-click inserts it into the editor.");
            ImGui::Dummy(ImVec2(0, 4));
        }
        if (ImGui::Button("Close", ImVec2(100, 0)))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    void drawRenamePopup() {
        if (openRename) {
            ImGui::OpenPopup("Rename tab");
            openRename = false;
        }
        if (!ImGui::BeginPopupModal("Rename tab", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
            return;
        if (ImGui::IsWindowAppearing())
            ImGui::SetKeyboardFocusHere();
        bool enter = ImGui::InputText("##rn", &renameBuf, ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::Button("OK") || enter) {
            if (renameTab >= 0 && renameTab < int(tabs.size()) && !isBlank(renameBuf))
                tabs[size_t(renameTab)]->title = trim(renameBuf);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    void drawDriverPopup() {
        if (openDriverPopup) {
            ImGui::OpenPopup("ODBC drivers");
            openDriverPopup = false;
            installMsg.clear();
            installError = false;
        }
        const auto area = ImGui::GetMainViewport()->WorkSize;
        const float font = ImGui::GetFontSize();
        ImGui::SetNextWindowSize({std::min(area.x * .94f, font * 44), std::min(area.y * .90f, font * 30)});
        if (!ImGui::BeginPopupModal("ODBC drivers", nullptr,
                                    ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar |
                                        ImGuiWindowFlags_NoScrollWithMouse))
            return;
        const std::string path = driversDir();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Download folder");
        ImGui::SameLine();
        if (ImGui::SmallButton("Copy path"))
            ImGui::SetClipboardText(path.c_str());
        ImGui::TextWrapped("%s", path.c_str());
        const float footer = ImGui::GetFrameHeightWithSpacing();
        if (ImGui::BeginChild("drvlist", ImVec2(0, -footer), ImGuiChildFlags_Borders)) {
            for (const auto &d : drivers) {
                if (d.source == "system")
                    continue;
                ImGui::PushID(d.name.c_str());
                ImGui::PushTextWrapPos(0);
                ImGui::TextUnformatted(d.name.c_str());
                ImGui::TextColored(kDim, "%s", d.description.c_str());
                ImGui::PopTextWrapPos();
                const bool installed =
                    d.installed || std::ranges::any_of(drivers, [&](const DriverInfo &system) {
                        return system.source == "system" &&
                               ConnectionForm::matches(d, lowerCase(system.name));
                    });
                if (installed)
                    ImGui::TextColored(kOk, "Installed");
                else if (d.downloadable) {
                    ImGui::BeginDisabled(running);
                    if (ImGui::SmallButton("Install")) {
                        installing = true;
                        installError = false;
                        installMsg = "Downloading...";
                        runAsync(
                            "Installing", [n = d.name] { installDriver(n); },
                            [this] {
                                installing = false;
                                installMsg = "Installed";
                                refreshDrivers();
                            });
                    }
                    ImGui::EndDisabled();
                }
                if (d.website.starts_with("https://")) {
                    if (installed || d.downloadable)
                        ImGui::SameLine();
                    ImGui::TextLinkOpenURL("Vendor downloads", d.website.c_str());
                } else if (!installed && !d.downloadable)
                    ImGui::TextDisabled("No download for this build");
                ImGui::Separator();
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
        if (ImGui::Button("Close", ImVec2(font * 6, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape))
            ImGui::CloseCurrentPopup();
        if (!installMsg.empty()) {
            ImGui::SameLine();
            if (installError) {
                if (ImGui::Button("Copy error"))
                    ImGui::SetClipboardText(installMsg.c_str());
                ImGui::SetItemTooltip("%s", installMsg.c_str());
            } else
                ImGui::TextUnformatted(installMsg.c_str());
        }
        ImGui::EndPopup();
    }

    void frame() {
        kErr = errorColor();
        kDim = lightTheme() ? ImVec4(.32f, .36f, .42f, 1) : ImVec4(.55f, .55f, .58f, 1);
        kOk = lightTheme() ? ImVec4(.07f, .42f, .22f, 1) : ImVec4(.45f, .80f, .50f, 1);
        poll();
        sessionTick();
        ImGuiViewport *vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(vp->WorkPos);
        ImGui::SetNextWindowSize(vp->WorkSize);
        ImGui::Begin(windowTitle.c_str(), nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
        const float statusH = ImGui::GetFrameHeightWithSpacing() + 2;
        const float bodyH = ImGui::GetContentRegionAvail().y - statusH;
        const float totalW = ImGui::GetContentRegionAvail().x;
        ImGui::BeginChild("left", ImVec2(leftW, bodyH));
        drawLeft();
        ImGui::EndChild();
        ImGui::SameLine(0, 0);
        splitter("##vsplit", &leftW, 260, totalW - 360, true, bodyH);
        ImGui::SameLine(0, 0);
        ImGui::BeginChild("right", ImVec2(0, bodyH));
        const float rightH = ImGui::GetContentRegionAvail().y;
        ImGui::BeginChild("editorpane", ImVec2(0, editorH));
        drawEditor();
        ImGui::EndChild();
        splitter("##hsplit", &editorH, 140, rightH - 120, false, ImGui::GetContentRegionAvail().x);
        ImGui::BeginChild("results", ImVec2(0, 0));
        drawResults();
        ImGui::EndChild();
        ImGui::EndChild();
        ImGui::Separator();
        if (running) {
            static constexpr char spin[] = "|/-\\";
            char s = spin[int(ImGui::GetTime() * 8) & 3];
            if (busyLabel == "Script")
                ImGui::Text("%c Running script: %d/%d", s, int(scriptDone), scriptTotal);
            else
                ImGui::Text("%c %s...", s, busyLabel.c_str());
        } else {
            if (statusErr)
                copyError(status);
            ImGui::TextColored(statusErr ? kErr : ImGui::GetStyleColorVec4(ImGuiCol_Text), "%s",
                               status.c_str());
        }
        ImGui::End();
        drawDriverPopup();
        drawHistoryPopup();
        drawRenamePopup();
        drawDialogs();
    }
};
