#include "../src/gui/Workspaces.h"
#include "imgui_internal.h"
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x))                                                                                            \
            throw std::runtime_error(#x);                                                                    \
    } while (false)

static void privateSql(bool enabled) {
#ifdef _WIN32
    _putenv_s("CARDINAL_PRIVATE_SQL", enabled ? "1" : "0");
#else
    setenv("CARDINAL_PRIVATE_SQL", enabled ? "1" : "0", 1);
#endif
}

int main() try {
    privateSql(false);
    auto home = fs::current_path() /
                ("frame-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
#ifdef _WIN32
    _putenv_s("CARDINAL_HOME", home.string().c_str());
#else
    setenv("CARDINAL_HOME", home.c_str(), 1);
#endif
    {
        ResultTab grid;
        grid.res.columns = {"amount"};
        grid.res.types = {"decimal"};
        grid.res.rows = {{"10"}, {"2"}, {std::nullopt}, {"2.0"}, {"NaN"}};
        grid.sortColumn = 0;
        grid.rebuildVisible();
        CHECK(grid.visible == std::vector<int>({2, 1, 3, 0, 4}));
        grid.descending = true;
        grid.rebuildVisible();
        CHECK(grid.visible == std::vector<int>({4, 0, 1, 3, 2}));
        grid.filter = "2";
        grid.rebuildVisible();
        CHECK(grid.visible == std::vector<int>({1, 3}));
        grid.filter.clear();
        grid.res.types = {"text"};
        grid.descending = false;
        grid.rebuildVisible();
        CHECK(grid.visible == std::vector<int>({2, 0, 1, 3, 4}));
    }
    ImGui::CreateContext();
    applyTheme(false);
    CHECK(ImGui::GetStyleColorVec4(ImGuiCol_CheckMark).x > ImGui::GetStyleColorVec4(ImGuiCol_CheckMark).z);
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {1360, 860};
    unsigned char *pixels;
    int w, h;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    {
        // Drag across a long line at fractional DPI, moving again in the release frame.
        Editor editor;
        editor.setText(std::string(60, 'x'));
        ImGui::GetStyle().FontScaleMain = 1.5f;
        ImVec2 start, end;
        sqltext::SchemaView schema;
        auto draw = [&] {
            ImGui::NewFrame();
            ImGui::SetNextWindowSize({900, 200});
            ImGui::Begin("Selection");
            start = ImGui::GetCursorScreenPos();
            start.x += ImGui::CalcTextSize("1").x + 25;
            start.y += 8;
            end = start;
            end.x += ImGui::CalcTextSize(std::string(50, 'x').c_str()).x;
            editor.draw("editor", {800, 100}, schema);
            ImGui::End();
            ImGui::Render();
        };
        draw();
        io.AddMousePosEvent(start.x, start.y);
        io.AddMouseButtonEvent(0, true);
        draw();
        io.AddMousePosEvent(end.x, end.y);
        draw();
        CHECK(editor.selection() == std::string(50, 'x'));
        io.AddMousePosEvent(start.x + (end.x - start.x) / 2, start.y);
        io.AddMouseButtonEvent(0, false);
        draw();
        CHECK(editor.selection() == std::string(25, 'x'));

        // A long table name widens the completion popup beyond its minimum row width.
        schema.tables = {"customer_transaction_history"};
        const std::vector<std::string> columns = {"customer_id"};
        schema.columns = [&](const std::string &) { return &columns; };
        editor.setText("");
        editor.focus();
        io.AddInputCharactersUTF8("customer_transaction_history.");
        draw();
        draw();
        auto *popup = ImGui::FindWindowByName("##ac_popup");
        CHECK(popup && popup->Active && popup->WorkRect.GetWidth() > 350);
        io.AddMousePosEvent(popup->WorkRect.Max.x - 5, popup->WorkRect.Min.y + 8);
        io.AddMouseButtonEvent(0, true);
        draw();
        io.AddMouseButtonEvent(0, false);
        draw();
        CHECK(editor.text() == "customer_transaction_history.customer_id");
        ImGui::GetStyle().FontScaleMain = 1;
    }
    {
        ConnectionForm form;
        const std::string original =
            "Driver={Test};Host=db;User ID=old;Password={a}};b};Port=123;Encrypt=yes";
        form.load(original);
        CHECK(form.lookup("server")->value == "db" && form.lookup("user")->value == "old" &&
              form.lookup("password")->value == "a};b");
        CHECK(form.apply(original) == original);
        form.lookup("user")->value = "new";
        form.lookup("password")->value = "x;y}z";
        form.lookup("port")->value.clear();
        form.lookup("database")->value = "sample";
        CHECK(form.apply(original) ==
              "Driver={Test};Host=db;User ID=new;Password={x;y}}z};Encrypt=yes;Database=sample;");
        form.load("");
        CHECK(form.lookup("password")->value.empty());
        form.lookup("dsn")->value = "local";
        form.lookup("user")->value = "me";
        form.lookup("password")->value = " secret ";
        CHECK(form.apply("") == "DSN=local;Uid=me;Pwd={ secret };");
        form.load("DSN=old;Encrypt=yes;");
        form.lookup("dsn")->value = "Local reporting";
        CHECK(form.apply("DSN=old;Encrypt=yes;") == "DSN=Local reporting;Encrypt=yes;");
        CHECK(withDriver(form.apply("DSN=old;Encrypt=yes;"), "demo") == "DSN=Local reporting;Encrypt=yes;");
        const auto catalog = listDrivers();
        form.load("", "PostgreSQL Unicode(x64)", catalog);
        CHECK(form.lookup("sslmode") && form.lookup("server")->key == "Servername");
        CHECK(form.apply("").starts_with("Driver={PostgreSQL Unicode(x64)};Servername=localhost;Port=5432;"));
        form.lookup("server")->value = "db";
        CHECK(form.apply("") == "Servername=db;");
        form.load("", "SQLite3 ODBC Driver", catalog);
        CHECK(form.lookup("database") && !form.lookup("server") && !form.lookup("password"));
        CHECK(form.apply("").starts_with("Driver={SQLite3 ODBC Driver};Database=:memory:;"));
        CHECK(form.apply("env:CARDINAL_DB_TEST") == "env:CARDINAL_DB_TEST");
        form.load("Driver={SnowflakeDSIIDriver};Warehouse=WH;Role=analyst;", "SQLite", catalog);
        CHECK(form.lookup("warehouse")->value == "WH" && form.lookup("role")->value == "analyst");
        form.lookup("schema")->value = "sales";
        CHECK(
            form.apply("Driver={SnowflakeDSIIDriver};Warehouse=WH;Role=analyst;").ends_with("Schema=sales;"));
        form.load("Custom={a;b};", "ODBC Driver 18 for SQL Server", catalog);
        CHECK(form.lookup("encrypt") && !form.lookup("port"));
        CHECK(form.apply("Custom={a;b};").ends_with("Custom={a;b}"));
        form.load("", "Microsoft Access Text Driver (*.txt, *.csv)", catalog);
        CHECK(form.lookup("dbq")->label == "Directory" && !form.lookup("server"));
        DriverInfo downloaded;
        downloaded.installed = true;
        downloaded.source = "downloaded";
        downloaded.match = "duckdb";
        downloaded.path = "/drivers/duckdb.so";
        downloaded.tmpl = "Driver={/drivers/duckdb.so};Database=:memory:;";
        form.load("", "DuckDB Driver", {downloaded});
        CHECK(form.apply("") == "Driver={DuckDB Driver};Database=:memory:;");
        form.load("", downloaded.path, {downloaded});
        CHECK(form.apply("") == downloaded.tmpl);
        form.load("", "IBM DATA SERVER DRIVER for ODBC - copy", catalog);
        CHECK(form.lookup("protocol") && form.lookup("server")->key == "Hostname");
        form.load("", "Unlisted}Driver", catalog);
        CHECK(form.apply("").starts_with("Driver={Unlisted}}Driver};"));
    }
    {
        Workspaces workspaces;
        auto &app = workspaces.current();
        CHECK(app.maxRows == 10000 && App::pageSize == 1000);
        ImGui::GetStyle().FontScaleMain = 1.5f;
        for (float width : {260.f, 500.f}) {
            ImGui::NewFrame();
            ImGui::SetNextWindowSize({width, 300});
            ImGui::Begin("Drivers");
            const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
            app.drawDriverControls();
            CHECK(ImGui::GetItemRectMax().x <= right);
            for (bool connected : {false, true}) {
                app.connected = connected;
                const auto start = ImGui::GetCursorScreenPos();
                app.drawConnectionActions();
                CHECK(ImGui::GetItemRectMax().x <= right);
                CHECK(ImGui::GetItemRectSize().x >=
                      ImGui::CalcTextSize("Disconnect").x + 2 * ImGui::GetStyle().FramePadding.x);
                if (width == 500.f)
                    CHECK(ImGui::GetItemRectMin().y == start.y && ImGui::GetItemRectMin().x > start.x);
            }
            app.connected = false;
            ImGui::End();
            ImGui::Render();
        }
        ImGui::GetStyle().FontScaleMain = 1;
        auto frame = [&] {
            ImGui::NewFrame();
            workspaces.frame();
            ImGui::Render();
        };
        // The text box beside the dropdown accepts unregistered names and library paths.
        auto picker = [&] {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos({40, 40});
            ImGui::SetNextWindowSize({360, 150});
            ImGui::Begin("Driver input");
            app.drawDriverControls();
            auto arrow = ImGui::GetItemRectMin();
            ImGui::End();
            ImGui::Render();
            return arrow;
        };
        auto arrow = picker();
        io.AddMousePosEvent(arrow.x - 60, arrow.y + 6);
        io.AddMouseButtonEvent(0, true);
        picker();
        io.AddMouseButtonEvent(0, false);
        picker();
        auto savedDrivers = std::move(app.drivers);
        app.drivers.clear();
        auto addDriver = [&](std::string name, std::string path = {}, bool installed = true) {
            auto &d = app.drivers.emplace_back();
            d.name = name;
            d.path = path;
            d.installed = installed;
        };
        addDriver("Other");
        addDriver("Demo catalog", "", false);
        addDriver("Demo ANSI");
        addDriver("Demo Unicode");
        addDriver("Downloaded", "/drivers/demo-unicode.so");
        auto key = [&](ImGuiKey k) {
            io.AddKeyEvent(k, true);
            picker();
            io.AddKeyEvent(k, false);
            picker();
        };
        io.AddInputCharactersUTF8("dEmO");
        picker();
        CHECK(app.driverListOpen && app.driverHighlight == -1);
        key(ImGuiKey_DownArrow);
        CHECK(app.driverHighlight == 0 && app.driver == "dEmO");
        io.AddInputCharactersUTF8(" uni");
        picker();
        CHECK(app.driverListOpen && app.driverHighlight == -1);
        key(ImGuiKey_DownArrow);
        key(ImGuiKey_Enter);
        CHECK(!app.driverListOpen && app.driver == "Demo Unicode");
        auto clickPicker = [&] {
            io.AddMouseButtonEvent(0, true);
            picker();
            io.AddMouseButtonEvent(0, false);
            picker();
        };
        clickPicker();
        io.AddInputCharactersUTF8("demo");
        picker();
        key(ImGuiKey_DownArrow);
        key(ImGuiKey_DownArrow);
        key(ImGuiKey_UpArrow);
        key(ImGuiKey_Enter);
        CHECK(app.driver == "Demo ANSI");
        clickPicker();
        io.AddInputCharactersUTF8("demo-uni");
        picker();
        key(ImGuiKey_DownArrow);
        key(ImGuiKey_Enter);
        CHECK(app.driver == "/drivers/demo-unicode.so");
        clickPicker();
        io.AddInputCharactersUTF8("custom-driver.so");
        picker();
        key(ImGuiKey_DownArrow);
        key(ImGuiKey_Enter);
        CHECK(app.driver == "custom-driver.so" && !app.driverListOpen);
        clickPicker();
        io.AddInputCharactersUTF8("demo");
        picker();
        key(ImGuiKey_Escape);
        CHECK(!app.driverListOpen);
        app.driver.clear();
        io.AddMousePosEvent(arrow.x + 5, arrow.y + 5);
        clickPicker();
        picker();
        picker();
        auto *suggestions = ImGui::FindWindowByName("##driverSuggestions");
        CHECK(app.driverListOpen && suggestions && suggestions->Active);
        io.AddInputCharactersUTF8("unicode");
        picker();
        picker();
        CHECK(app.driver == "unicode" && app.driverListOpen);
        io.AddMousePosEvent(suggestions->WorkRect.Min.x + 20, suggestions->WorkRect.Min.y + 6);
        clickPicker();
        CHECK(!app.driverListOpen && app.driver == "Demo Unicode");
        app.drivers = std::move(savedDrivers);
        app.driver.clear();
        // At high DPI the path and footer stay fixed, with only the catalog scrolling.
        io.DisplaySize = {660, 410};
        ImGui::GetStyle().FontScaleMain = 1.5f;
        app.openDriverPopup = true;
        frame();
        frame();
        frame();
        auto *modal = ImGui::FindWindowByName("ODBC drivers");
        CHECK(modal && modal->Active && !modal->ScrollbarX && !modal->ScrollbarY);
        CHECK(modal->ScrollMax.y == 0 && modal->ScrollMax.x == 0);
        bool listScrolls = false;
        for (auto *window : ImGui::GetCurrentContext()->Windows)
            if (window->Active && window->ParentWindow == modal &&
                std::string_view(window->Name).contains("drvlist"))
                listScrolls = window->ScrollbarY && !window->ScrollbarX;
        CHECK(listScrolls);
        io.AddKeyEvent(ImGuiKey_Escape, true);
        frame();
        io.AddKeyEvent(ImGuiKey_Escape, false);
        frame();
        CHECK(!modal->Active);
        io.DisplaySize = {1360, 860};
        ImGui::GetStyle().FontScaleMain = 1;
        // Exercise the toolbar and a jump beyond the first clipped page in a filtered grid.
        frame();
        frame();
        io.AddMousePosEvent(io.DisplaySize.x - 16, 9);
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
        CHECK(lightTheme());
        CHECK(ImGui::GetStyleColorVec4(ImGuiCol_CheckMark).x >
              ImGui::GetStyleColorVec4(ImGuiCol_CheckMark).z);
        {
            auto &grid = app.cur().results.emplace_back();
            grid.uid = app.nextResultUid++;
            grid.title = "Navigation";
            grid.res.columns = {"label"};
            grid.res.types = {"text"};
            grid.filter = "keep";
            for (int i = 0; i < 400; ++i)
                grid.res.rows.push_back({i % 2 ? "keep" : "skip"});
            frame();
            frame();
            CHECK(grid.visible.size() == 200);
            io.AddKeyEvent(ImGuiMod_Ctrl, true);
            io.AddKeyEvent(ImGuiKey_G, true);
            frame();
            io.AddKeyEvent(ImGuiKey_G, false);
            io.AddKeyEvent(ImGuiMod_Ctrl, false);
            frame();
            frame();
            CHECK(ImGui::GetCurrentContext()->OpenPopupStack.Size == 1);
            io.AddInputCharactersUTF8("180");
            frame();
            io.AddKeyEvent(ImGuiKey_Enter, true);
            frame();
            io.AddKeyEvent(ImGuiKey_Enter, false);
            frame();
            frame();
            CHECK(grid.anchor == 179 && grid.selected == std::set<int>{359});
            bool scrolled = false;
            for (auto *window : ImGui::GetCurrentContext()->Windows)
                if (window->Active && window->Scroll.y > 1000)
                    scrolled = true;
            CHECK(scrolled);
            app.cur().results.clear();
        }
        applyTheme(false);

        // A scaled input needs the full top and bottom padding in addition to five lines.
        app.connStr = "line 1\nline 2\nline 3\nline 4\nline 5";
        const auto originalStyle = ImGui::GetStyle();
        for (float scale : {1.f, 1.75f, 2.f}) {
            ImGui::GetStyle() = originalStyle;
            ImGui::GetStyle().ScaleAllSizes(scale);
            ImGui::GetStyle().FontScaleDpi = scale;
            frame();
            frame();
            bool fits = false;
            for (auto *window : ImGui::GetCurrentContext()->Windows)
                if (window->Active && std::string_view(window->Name).contains("##cs"))
                    fits = !window->ScrollbarY && window->ScrollMax.y == 0;
            CHECK(fits);
        }
        ImGui::GetStyle() = originalStyle;
        const std::string longString = "Server=" + std::string(600, 'x') + ";";
        app.connStr = longString;
        frame();
        frame();
        bool wrapped = false;
        for (auto *window : ImGui::GetCurrentContext()->Windows)
            if (std::string_view(window->Name).contains("##cs"))
                wrapped = window->ScrollMax.y > 0 && window->ScrollMax.x == 0;
        CHECK(wrapped && app.connStr == longString);
        app.connStr.clear();
        static std::string copied;
        ImGui::GetPlatformIO().Platform_SetClipboardTextFn = [](ImGuiContext *, const char *text) {
            copied = text;
        };
        const std::string diagnostic = std::string(1000, 'x') + "\nsecond line";
        app.setStatus(diagnostic, true);
        frame();
        io.AddMousePosEvent(20, io.DisplaySize.y - 16);
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
        CHECK(copied == diagnostic);
        app.newTab("empty.sql");
        auto &file = app.cur();
        CHECK(!file.unsaved());
        file.path = "empty.sql";
        file.ed.setText("select 1");
        file.savedVersion = file.ed.version();
        CHECK(!file.unsaved());
        file.ed.replaceAll("select 1", "");
        CHECK(file.ed.text().empty() && file.unsaved());
        app.closeTab(1);
        CHECK(app.tabs.size() == 2 && app.closeId == file.id);
        app.saveSession();
        privateSql(true);
        {
            Workspaces isolated;
            auto &scratch = isolated.current();
            CHECK(scratch.tabs.size() == 1 && scratch.history.empty());
            scratch.cur().ed.setText("select 'private'");
            CHECK(isolated.hasEdits());
            scratch.writeSession = true;
            scratch.saveSession();
        }
        privateSql(false);
        {
            App reopened;
            CHECK(reopened.cur().ed.text().empty() && reopened.cur().unsaved());
        }
        app.closeId = -1;
        app.closeTab(1, true);
        CHECK(withDriver("Pwd={a}};Driver=fake};Server=x", "test") ==
              "Driver={test};Pwd={a}};Driver=fake};Server=x");
        for (std::string cs : {"Server=x; dRiVeR =other", "DSN=sample", "FileDSN=test.dsn"})
            CHECK(withDriver(cs, "test") == cs);
        app.driver = "test";
        app.name = "saved";
        app.connStr = "Database=:memory:";
        app.saveCurrent();
        CHECK(app.saved.size() == 1 && app.saved[0].driver == "test");
        CHECK(app.saved[0].connectionString == app.connStr);
        app.driver.clear();
        app.saveCurrent();
        CHECK(app.saved[0].driver.empty());
        Editor selection;
        auto checkSelection = [&](sqltext::Dialect mode, const std::string &sql,
                                  const std::string &expected) {
            selection.setDialect(mode);
            selection.setText(sql);
            CHECK(selection.findNext(sql));
            CHECK(selection.statementsForRun(false) == std::vector<std::string>{expected});
            CHECK(selection.statementsForRun(true) == selection.statementsForRun(false));
        };
        checkSelection(sqltext::Dialect::MySQL, "DELIMITER $$\nSELECT 1$$\nDELIMITER ;", "SELECT 1");
        checkSelection(sqltext::Dialect::Oracle, "BEGIN proc(); END;\n/", "BEGIN proc(); END;");
        selection.setDialect(sqltext::Dialect::SQLite);
        selection.setText("SELECT ';'; SELECT 2;");
        CHECK(selection.statementsForRun(false) == std::vector<std::string>{"SELECT ';'"});
        CHECK(selection.statementsForRun(true).size() == 2);
        selection.setText("-- comment only");
        CHECK(selection.statementsForRun(false).empty());
        auto &ed = app.cur().ed;
        ed.setText("select 1;select 2;");
        CHECK(ed.findNext("2"));
        CHECK(ed.selection() == "2");
        ed.replaceAll("2", "3");
        CHECK(ed.text() == "select 1;select 3;");
        app.closeTab(0);
        CHECK(app.closeId != -1);
        app.closeId = -1;
        app.showFind = app.showFiles = app.showOptions = true;
        frame();
        if (auto driver = env("CARDINAL_TEST_SQLITE_DRIVER"); !driver.empty()) {
            app.driver = driver;
            app.startupTab = app.cur().id;
            app.startupSql = "SELECT 42";
            app.runAfterConnect = true;
            app.connect();
            app.newTab("Other");
            app.cur().ed.setText("select 20");
            for (int i = 0; i < 5000 && app.running; ++i) {
                frame();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            CHECK(!app.running);
            CHECK(app.connected);
            CHECK(app.tabs[0]->results.size() == 1);
            CHECK(app.tabs[0]->results[0].res.rows.at(0).at(0) == "42");
            CHECK(app.tabs[1]->results.empty());
            auto waitForQuery = [&] {
                for (int i = 0; i < 5000 && app.running; ++i) {
                    app.poll();
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                CHECK(!app.running);
            };
            // Metadata follows the requesting editor even if the user switches tabs.
            app.activeTab = 1;
            app.showMetadata("info");
            app.activeTab = 0;
            waitForQuery();
            CHECK(app.cur().results.size() == 1 && app.tabs[1]->results.size() == 1);
            app.activeTab = 1;
            CHECK(app.cur().ed.text() == "select 20");
            CHECK(app.cur().results.front().title == "info");
            CHECK(app.cur().results.front().res.indexOf("property") == 0);
            CHECK(app.cur().results.front().res.indexOf("value") == 1);
            CHECK(!app.cur().results.front().res.rows.empty());
            // A single query keeps its cursor between pages. Use a second tab to take it over.
            const std::string series =
                "WITH RECURSIVE seq(i) AS (SELECT 1 UNION ALL SELECT i+1 FROM seq WHERE i<2300) "
                "SELECT i, 'small', NULL, '' FROM seq";
            app.maxRows = 2100;
            auto runSeries = [&] {
                app.startStatements(app.cur().id, {series}, false);
                waitForQuery();
                CHECK(!app.statusErr && app.cur().results.size() == 1);
                const auto &r = app.cur().results.front();
                CHECK(r.res.more && r.res.count == 1000 && app.cursorUid == r.uid);
                CHECK(r.res.rows[0][1] == "small" && !r.res.rows[0][2] && r.res.rows[0][3] == "");
            };
            runSeries();
            {
                auto &r = app.cur().results.front();
                frame();
                frame();
                CHECK(!app.running && r.visible.size() == 1000);
                for (auto *window : ImGui::GetCurrentContext()->Windows)
                    if (window->Active && window->ScrollMax.y > 10000)
                        ImGui::SetScrollY(window, window->ScrollMax.y);
                frame();
                CHECK(app.running && app.busyLabel == "Fetching rows");
                waitForQuery();
                CHECK(r.visible.size() == 2000 && r.visible.back() == 1999);
                CHECK(r.res.more && r.res.count == 2000 && r.res.rows[1000][0] == "1001");
                app.fetchRows(r, true);
                waitForQuery();
                CHECK(!r.res.more && r.res.truncated && r.res.count == 2100 && !app.cursorUid);
                CHECK(r.res.rows.back()[0] == "2100");
            }
            app.maxRows = 3000;
            runSeries();
            app.fetchRows(app.cur().results.front(), true);
            waitForQuery();
            CHECK(!app.cursorUid && !app.cur().results.front().res.truncated);
            CHECK(app.cur().results.front().res.count == 2300);
            runSeries();
            app.tables.emplace_back().name = "sqlite_master";
            app.requestColumns(app.tables.size() - 1);
            app.poll();
            CHECK(!app.running && !app.colQueue.empty());
            app.stopPaging();
            waitForQuery();
            CHECK(!app.cursorUid && app.cur().results.front().res.truncated);
            CHECK(app.colQueue.empty() && !app.tables.back().queued);
            app.tables.pop_back();
            runSeries();
            app.newTab("Next query");
            app.startStatements(app.cur().id, {"SELECT 99"}, false);
            waitForQuery();
            CHECK(!app.cursorUid && app.cur().results.front().res.rows[0][0] == "99");
            CHECK(app.tabs[1]->results.front().res.truncated && !app.tabs[1]->results.front().res.more);
            app.closeTab(2, true);
            runSeries();
            app.cur().results.clear();
            app.poll();
            waitForQuery();
            CHECK(!app.cursorUid);
            app.startStatements(app.cur().id, {series, "SELECT 2"}, true);
            waitForQuery();
            CHECK(!app.cursorUid && app.cur().results.size() == 2 && app.cur().results[0].res.count == 2300);
            app.maxRows = 1000;
            // Exercise the SQL Server batch separator through the real selection path.
            auto &editor = app.cur().ed;
            editor.setDialect(sqltext::Dialect::SqlServer);
            editor.setText("SELECT 7\nGO\nSELECT 8");
            CHECK(editor.findNext("SELECT 7\nGO"));
            app.runCurrent(false);
            waitForQuery();
            CHECK(!app.statusErr && app.history.back().sql == "SELECT 7");
            CHECK(app.history.back().rows == 1 && app.cur().results.size() == 1);
            CHECK(app.cur().results[0].res.rows.at(0).at(0) == "7");
            editor.setDialect(sqltext::Dialect::SQLite);
            editor.setText("SELECT 1; SELECT * FROM missing_table; SELECT 3;");
            for (bool keepGoing : {false, true}) {
                app.continueOnError = keepGoing;
                app.runCurrent(true);
                waitForQuery();
                CHECK(app.statusErr && app.status.starts_with("Result 2 failed"));
                CHECK(app.cur().results.size() == (keepGoing ? 3u : 2u));
                CHECK(!app.cur().results[1].error.empty());
                CHECK(app.history.back().ok == keepGoing);
            }
            // Double-click an identifier that needs quoting without changing the SQL editor.
            app.db.execute("CREATE TABLE \"test data\" (id INTEGER PRIMARY KEY)");
            app.db.execute("INSERT INTO \"test data\" VALUES (42)");
            app.refreshSchema();
            waitForQuery();
            app.tableFilter = "test data";
            frame();
            frame();
            auto &tab = app.cur();
            const auto before = tab.ed.text();
            const auto resultCount = tab.results.size();
            ImGuiWindow *schema = nullptr;
            for (auto *window : ImGui::GetCurrentContext()->Windows)
                if (window->Active && std::string_view(window->Name).contains("/schema_"))
                    schema = window;
            CHECK(schema);
            io.AddMousePosEvent(schema->WorkRect.Min.x + 45, schema->WorkRect.Min.y + 6);
            for (int click = 0; click < 2; ++click) {
                io.AddMouseButtonEvent(0, true);
                frame();
                io.AddMouseButtonEvent(0, false);
                frame();
            }
            waitForQuery();
            CHECK(tab.ed.text() == before && tab.results.size() == resultCount + 1);
            CHECK(tab.results.back().res.rows.at(0).at(0) == "42");
            app.tableFilter.clear();
            app.selectTab = app.tabs[0]->id;
            frame();
            frame();
            frame();
        }
        workspaces.add();
        auto &other = workspaces.current();
        other.cur().ed.setText("select 77");
        frame();
        frame();
        if (app.connected) {
            CHECK(other.driver.empty());
            other.driver = app.driver;
            other.connStr = app.connStr;
            other.connect();
            for (int i = 0; i < 5000 && other.running; ++i) {
                frame();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            CHECK(other.connected);
            app.db.execute("CREATE TABLE rows_test (id INTEGER PRIMARY KEY, label VARCHAR(100))");
            app.db.execute("INSERT INTO rows_test VALUES (1,'one'),(2,'two')");
            auto columns =
                app.db.metadata("columns", "", "rows_test", 10000, "", {"COLUMN_NAME", "TYPE_NAME"});
            CHECK(columns.columns.size() == 2 && columns.rows.at(1).at(0) == "label");
            QueryResult original;
            auto view = readTable(app.db, "", "rows_test", original, 10, 1);
            CHECK(original.rows.size() == 2 && !view.editable(1, original));
            try {
                view.keys = tableKeys(app.db.metadata("keys", "", "rows_test"), original);
            } catch (const DbError &e) {
                throw std::runtime_error(std::string("rows_test primary key lookup: ") + e.what());
            }
            CHECK(!view.editable(0, original) && view.editable(1, original));
            auto first = view.update(app.db, original, 0, 1, "changed");
            auto second = view.update(app.db, original, 1, 1, Cell{});
            app.db.execute("UPDATE rows_test SET label='other' WHERE id=2");
            bool conflict = false;
            try {
                applyChanges(app.db, {first, second});
            } catch (const DbError &) {
                conflict = true;
            }
            CHECK(conflict && !app.db.manual());
            CHECK(app.db.execute("SELECT label FROM rows_test WHERE id=1")[0].rows[0][0] == "one");
            applyChanges(app.db, {first});
            auto changed = app.db.execute("SELECT * FROM rows_test")[0];
            CHECK(changed.rows.at(0)[1] == "changed");
            CHECK(compareResults(original, changed).count == 4);
            CHECK(compareResults(changed, changed).count == 0);
            app.db.execute("CREATE TABLE child(ref INTEGER REFERENCES rows_test(id))");
            auto fk = app.db.metadata("foreign-keys", "", "child");
            CHECK(fk.rows.size() == 1);
            ImGui::NewFrame();
            ImGui::Begin("Diagram");
            drawRelations(fk);
            ImGui::End();
            ImGui::Render();
            app.db.control("begin");
            CHECK(workspaces.hasTransaction() && !other.db.manual());
            app.db.control("rollback");
        }
        other.saveSession();
        App restoredSecond(1);
        CHECK(restoredSecond.cur().ed.text() == "select 77");
        app.saveSession();
        App restored;
        CHECK(restored.tabs[0]->ed.text() == "select 1;select 3;");
    }
    ImGui::DestroyContext();
    fs::remove_all(home);
} catch (const std::exception &e) {

    std::cerr << e.what() << '\n';
    return 1;
}
