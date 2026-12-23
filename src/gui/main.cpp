#include "Workspaces.h"

static void usage() {
    puts("cardinal [-s CONNECTION_STRING | -c SAVED_NAME] [--sql TEXT] [--run]\n"
         "  -s/-c   prefill the connection and connect on start\n"
         "  --sql   put TEXT into a new tab;  --run  run it as a script after connecting\n"
         "Keys: Ctrl+Enter run statement/selection | F5 run script | Ctrl+Space complete | Ctrl+/ comment\n"
         "      Ctrl+T new tab | Ctrl+W close tab | Ctrl+H history");
}

int main(int argc, char **argv) try {
    std::string raw, profile, sql, driver;
    bool run = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() {
            if (i + 1 >= argc)
                throw std::invalid_argument("Missing " + a);
            return std::string(argv[++i]);
        };
        if (a == "--help" || a == "-h") {
            usage();
            return 0;
        }
        if (a == "--run")
            run = true;
        else if (a == "--sql")
            sql = next();
        else if (a == "-s" || a == "--connection-string")
            raw = next();
        else if (a == "-c" || a == "--connection")
            profile = next();
        else
            throw std::invalid_argument("Unknown option " + a);
    }
    if (!profile.empty()) {
        if (!raw.empty())
            throw std::invalid_argument("Choose one connection");
        auto c = ConnectionStore::get(profile);
        if (!c)
            throw std::invalid_argument("Unknown connection");
        raw = c->connectionString;
        driver = c->driver;
    }
    bool autoConnect = !isBlank(raw);
    if (run && (!autoConnect || isBlank(sql)))
        throw std::invalid_argument("--run requires -c or -s and explicit --sql");
    Workspaces workspaces;
    auto &app = workspaces.current();
    app.name = profile;
    app.connStr = raw;
    app.driver = driver;
    if (!sql.empty()) {
        app.newTab("Command line");
        app.cur().ed.setText(sql);
        if (run) {
            app.runAfterConnect = true;
            app.startupSql = sql;
            app.startupTab = app.cur().id;
        }
    }
    if (!glfwInit())
        return 1;
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
#ifdef __APPLE__
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
#else
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
#endif
    GLFWwindow *win = glfwCreateWindow(1360, 860, "Cardinal", nullptr, nullptr);
    if (!win) {
        glfwTerminate();
        return 1;
    }
    glfwMakeContextCurrent(win);
    glfwSwapInterval(1);
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    applyTheme(false);
    ImGuiStyle &style = ImGui::GetStyle();
    style.FrameRounding = style.ChildRounding = style.PopupRounding = style.TabRounding = 3;
    float sx = 1, sy = 1;
    glfwGetWindowContentScale(win, &sx, &sy);
    if (sx > 1.01f) {
        style.ScaleAllSizes(sx);
        style.FontScaleDpi = sx;
    }
    if (const char *font = getenv("CARDINAL_FONT")) { // optional TTF for non-Latin text
        ImFontGlyphRangesBuilder b;
        b.AddRanges(io.Fonts->GetGlyphRangesDefault());
        b.AddRanges(io.Fonts->GetGlyphRangesCyrillic());
        b.AddRanges(io.Fonts->GetGlyphRangesGreek());
        b.AddRanges(io.Fonts->GetGlyphRangesVietnamese());
        static ImVector<ImWchar> ranges;
        b.BuildRanges(&ranges);
        io.Fonts->AddFontFromFileTTF(font, 16.0f, nullptr, ranges.Data);
    }
    ImGui_ImplGlfw_InitForOpenGL(win, true);
#ifdef __APPLE__
    ImGui_ImplOpenGL3_Init("#version 150");
#else
    ImGui_ImplOpenGL3_Init("#version 130");
#endif
    app.writeSession = true;
    if (autoConnect)
        app.connect();
    while (!workspaces.current().exitNow) {
        glfwPollEvents();
        if (glfwWindowShouldClose(win)) {
            if (!workspaces.hasTransaction() && !workspaces.hasEdits())
                break;
            glfwSetWindowShouldClose(win, GLFW_FALSE);
            workspaces.current().confirmExit = true;
        }
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();
        workspaces.frame();
        ImGui::Render();
        int w, h;
        glfwGetFramebufferSize(win, &w, &h);
        glViewport(0, 0, w, h);
        glClearColor(0.08f, 0.08f, 0.09f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(win);
    }
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(win);
    glfwTerminate();
    return 0;
} catch (const std::exception &e) {

    std::cerr << e.what() << '\n';
    return 1;
}
