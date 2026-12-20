#pragma once
#ifdef ASI_OVERLAY
#include "DXBC.hpp"
#include "../Overlay.hpp"

namespace asi_overlay::shaders
{
    struct Editor
    {
        char filter[9]{};
        bool used{}, hlsl{};
        std::vector<char> buffer;
        std::string assembly;
        Shader* loaded{};
        std::vector<size_t> visible;

        Source Original(const Shader& shader) const
        {
            return shader.profile.empty() ? Source{ assembly } : Source{ "// " + shader.profile + " HLSL, entry point main\n", true };
        }

        void Set(const Source& source)
        {
            hlsl = source.hlsl;
            buffer.resize(Source::Limit + 1);
            if (source.text.size() > Source::Limit)
                strcpy_s(buffer.data(), buffer.size(), "// Source exceeds the editor size limit.");
            else
                strcpy_s(buffer.data(), buffer.size(), source.text.c_str());
        }

        // A newly registered page can inherit an existing selection from the device.
        void Sync(Shader& shader)
        {
            if (loaded == &shader)
                return;
            assembly = Disassemble(shader.code);
            if (shader.profile.empty())
                shader.Inspect(assembly);
            else
                shader.layout = BufferLayout(shader.code);
            Set(shader.replacement ? shader.applied : Original(shader));
            loaded = &shader;
        }

        template<class State>
        void Draw(State& state)
        {
            std::lock_guard lock(state.mutex);
            state.watching = State::active = true;
            if (!state.complete)
                ImGui::TextUnformatted("Some device hooks were unavailable.");
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9);
            ImGui::InputTextWithHint("##crc", "CRC32", filter, sizeof(filter),
                ImGuiInputTextFlags_CharsHexadecimal | ImGuiInputTextFlags_CharsUppercase);
            ImGui::SameLine();
            ImGui::Checkbox("Used this frame", &used);
            ImGui::SameLine();
            ImGui::Text("%zu created", state.entries.size());

            auto line = ImGui::GetTextLineHeightWithSpacing();
            if (ImGui::BeginChild("##list", { 0, line * 6 }, ImGuiChildFlags_Borders))
            {
                visible.clear();
                for (size_t i = 0; i < state.entries.size(); ++i)
                {
                    auto& s = state.entries[i];
                    if ((!used || s.last) && s.hash.find(filter) != std::string::npos)
                        visible.push_back(i);
                }
                ImGuiListClipper clipper;
                clipper.Begin(int(visible.size()));
                while (clipper.Step())
                {
                    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
                    {
                        auto order = visible[i] + 1;
                        auto& s = state.entries[order - 1];
                        auto name = std::format("{}  {}  {}    {} draws{}{}{}###{}", order, s.Target(), s.hash,
                            s.last, s.deleted ? "  deleted" : s.replacement ? "  edited" : "", s.hidden ? "  hidden" : "",
                            !s.message.empty() && !s.replacement ? "  *" : "", order);
                        if (ImGui::Selectable(name.c_str(), state.selected == &s))
                            state.selected = &s;
                    }
                }
            }
            ImGui::EndChild();
            if (!state.selected)
                return;
            auto& s = *state.selected;
            Sync(s);
            ImGui::Text("%s  %s", s.hash.c_str(), s.Target().c_str());
            ImGui::SameLine();
            ImGui::Checkbox("Hide draws", &s.hidden);
            if (!s.profile.empty())
            {
                if (ImGui::CollapsingHeader("Original disassembly"))
                {
                    if (ImGui::BeginChild("##asm", { 0, line * 10 }, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar))
                        ImGui::TextUnformatted(assembly.c_str());
                    ImGui::EndChild();
                }
                if (ImGui::CollapsingHeader("Constant buffers"))
                    ImGui::TextUnformatted(s.layout.c_str());
                ImGui::TextUnformatted("HLSL (main)");
            }
            else if (!State::Legacy && ((s.code.front() >> 8) & 255) >= 2)
            {
                ImGui::SameLine();
                ImGui::Checkbox("HLSL (main)", &hlsl);
            }
            if (s.profile.empty() && ImGui::CollapsingHeader("Float constants at first draw of frame"))
                for (auto& [reg, v] : s.constants)
                    ImGui::Text("c%u   %.5g   %.5g   %.5g   %.5g", reg, v[0], v[1], v[2], v[3]);
            ImGui::BeginDisabled(s.deleted);
            if (ImGui::Button("Apply"))
                state.Apply(s, { buffer.data(), hlsl });
            ImGui::SameLine();
            if (ImGui::Button("Revert"))
            {
                state.Drop(s);
                s.message.clear();
                s.hidden = false;
                Set(Original(s));
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Save"))
            {
                Source source{ buffer.data(), hlsl };
                s.message = source.Save(state.folder, s.hash) ? "Saved" : "Save failed";
                state.overrides = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Load"))
            {
                Source source;
                if (source.Load(state.folder, s.hash) && (s.profile.empty() || source.hlsl))
                {
                    Set(source);
                    s.message = "Loaded. Apply to compile.";
                }
                else
                    s.message = "No readable override";
            }
            if (s.replacement && s.profile.empty())
            {
                ImGui::SameLine();
                if (ImGui::Button("Original ASM"))
                    Set(Original(s));
            }
            if (!s.message.empty())
                ImGui::TextWrapped("%s", s.message.c_str());
            ImGui::PushID(&s);
            ImGui::InputTextMultiline("##source", buffer.data(), buffer.size(),
                { -1, (std::max)(line * 6, ImGui::GetContentRegionAvail().y - 2) }, ImGuiInputTextFlags_AllowTabInput);
            ImGui::PopID();
        }
    };

    template<class State>
    void RegisterPage(const std::shared_ptr<State>& state)
    {
        static std::mutex pageMutex;
        std::lock_guard lock(pageMutex);
        static std::weak_ptr<State> current;
        static int page{};
        if (current.lock() == state)
            return;
        current = state;
        if (page)
            Overlay::Remove(page);
        auto draw = [weak = current, editor = std::make_shared<Editor>()](OverlayUI&)
        {
            if (auto state = weak.lock())
                editor->Draw(*state);
        };
        page = []<class Host>(DrawFunction callback)
        {
            if constexpr (requires { Host::AddFullPage("Debug", "Shaders", callback); })
                return Host::AddFullPage("Debug", "Shaders", callback);
            else
                return Host::AddPage("Debug", "Shaders", callback);
        }.template operator()<Overlay>(draw);
    }

}
#endif
