#pragma once
#include "OdbcConnection.h"
#include "Theme.h"

// Show each column mapping separately so composite foreign keys stay visible.
inline void drawRelations(const QueryResult &r) {
    int ft = r.indexOf("FKTABLE_NAME"), fc = r.indexOf("FKCOLUMN_NAME"), pt = r.indexOf("PKTABLE_NAME"),
        pc = r.indexOf("PKCOLUMN_NAME");
    if (ft < 0 || fc < 0 || pt < 0 || pc < 0 || r.rows.empty()) {
        ImGui::TextDisabled("No foreign-key mappings available.");
        return;
    }
    if (ImGui::BeginChild("relations", ImVec2(0, 0), ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_HorizontalScrollbar)) {
        float line = ImGui::GetTextLineHeightWithSpacing();
        float span = std::max(250.f, (ImGui::GetContentRegionAvail().x - 100.f) / 2);
        ImGuiListClipper clip;
        clip.Begin(int(r.rows.size()));
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
                auto &row = r.rows[i];
                auto dl = ImGui::GetWindowDrawList();
                auto pos = ImGui::GetCursorScreenPos();
                auto node = [&](float x, int name, int column, int schema, ImU32 accent) {
                    std::string prefix = schema >= 0 ? row[schema].value_or("") : "";
                    std::string title = (prefix.empty() ? "" : prefix + ".") + row[name].value_or("?");
                    float y = pos.y;
                    dl->AddRectFilled({x, y}, {x + span, y + line * 3},
                                      lightTheme() ? IM_COL32_WHITE : IM_COL32(39, 46, 57, 255), 5);
                    dl->AddRectFilled({x, y}, {x + 4, y + line * 3}, accent);
                    dl->PushClipRect({x, y}, {x + span - 4, y + line * 3}, true);
                    dl->AddText({x + 12, y + line * .45f}, accent, title.c_str());
                    dl->AddText({x + 12, y + line * 1.55f}, ImGui::GetColorU32(ImGuiCol_Text),
                                row[column].value_or("?").c_str());
                    dl->PopClipRect();
                };
                node(pos.x, ft, fc, r.indexOf("FKTABLE_SCHEM"), ImGui::GetColorU32(ImGuiCol_TextLink));
                float x = pos.x + span, y = pos.y + line * 1.5f;
                auto color = lightTheme() ? IM_COL32(15, 100, 70, 255) : IM_COL32(133, 215, 178, 255);
                dl->AddLine({x, y}, {x + 80, y}, color, 2);
                dl->AddTriangleFilled({x + 80, y}, {x + 70, y - 5}, {x + 70, y + 5}, color);
                node(x + 80, pt, pc, r.indexOf("PKTABLE_SCHEM"), color);
                ImGui::Dummy({span * 2 + 80, line * 3.5f});
            }
    }
    ImGui::EndChild();
}
