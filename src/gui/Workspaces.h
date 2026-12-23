#pragma once
#include "App.h"

// Each workspace owns its connection, pending work, transaction state, schema and editor tabs.
struct Workspaces {
    std::vector<std::unique_ptr<App>> items;
    size_t selected = 0;

    Workspaces() { items.push_back(std::make_unique<App>()); }

    App &current() { return *items.at(selected); }

    void add() {
        auto app = std::make_unique<App>(items.size());
        app->writeSession = true;
        app->baseline = items.front()->baseline;
        items.push_back(std::move(app));
        selected = items.size() - 1;
    }

    bool hasEdits() const {
        for (auto &app : items)
            for (auto &t : app->tabs) {
                if (app->privateSql && t->unsaved())
                    return true;
                for (auto &r : t->results)
                    if (!r.edits.empty())
                        return true;
            }
        return false;
    }

    bool hasTransaction() const {
        return std::ranges::any_of(items, [](auto &app) { return app->db.manual(); });
    }

    void frame() {
        for (size_t i = 0; i < items.size(); ++i) {
            if (i == selected)
                continue;
            items[i]->poll();
            items[i]->sessionTick();
        }
        if (ImGui::BeginMainMenuBar()) {
            if (ImGui::BeginMenu("Connections")) {
                for (size_t i = 0; i < items.size(); ++i) {
                    auto &app = *items[i];
                    auto title =
                        std::to_string(i + 1) + "  " + (app.connected ? app.connLabel : "Disconnected");
                    if (app.db.manual())
                        title += "  [transaction]";
                    if (app.running)
                        title += "  [busy]";
                    if (ImGui::MenuItem(title.c_str(), nullptr, i == selected)) {
                        selected = i;
                        app.attempt([&] {
                            app.saved = ConnectionStore::load();
                            app.selSaved = -1;
                            app.refreshDrivers();
                        });
                    }
                }
                ImGui::Separator();
                if (ImGui::MenuItem("New workspace"))
                    current().attempt([&] { add(); });
                ImGui::EndMenu();
            }
            current().drawOdbcMenu();
            ImGui::TextDisabled("Workspace %zu   /   %s", selected + 1,
                                current().connected ? current().connLabel.c_str() : "Disconnected");
            if (hasTransaction())
                ImGui::TextColored(errorColor(), "  Open transaction");
            themeButton();
            ImGui::EndMainMenuBar();
        }
        current().frame();
    }
};
