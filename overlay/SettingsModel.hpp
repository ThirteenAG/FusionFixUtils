#pragma once
#include "../asi_settings/asi_settings.hpp"
#include <set>

namespace asi_overlay
{
    // No storage implementation here: even preset changes go through the live API.
    inline bool HasApi(const AsiSettingsApi* api, size_t end)
    {
        return api && ASI_SETTINGS_VERSION_MAJOR_OF(api->version) == ASI_SETTINGS_VERSION_MAJOR && api->size >= end;
    }
#define OVERLAY_HAS(api, member) (HasApi(api, offsetof(AsiSettingsApi, member) + sizeof((api)->member)) && (api)->member)

    struct Change
    {
        size_t plugin;
        std::string id, label, before, after, description;
        bool restart;
        std::string beforeText, afterText; // display only; `after` is the value that is set
    };

    // A plugin's settings in the hub's order: the menu's pages with their groups, then Advanced (not in the game's
    // menu: editor and file settings) and Compatibility (settings on compatibility pages), both grouped by their
    // section of the file. Empty pages and groups are left out.
    enum class Tier { Menu, Advanced, Compatibility };

    struct GroupView
    {
        std::string title;                                  // resolved text (a section name for Advanced/Compatibility)
        std::vector<const asi_settings::Setting*> settings;
    };

    struct PageView
    {
        std::string id;                                     // the page id, or "advanced" / "compatibility" for those tiers
        std::string title;
        Tier tier = Tier::Menu;
        std::vector<GroupView> groups;
        size_t Count() const { size_t n = 0; for (auto& g : groups) n += g.settings.size(); return n; }
    };

    class SettingsModel
    {
        // A plugin's settings file, parsed again only when it was written
        struct StoredFile
        {
            asi_settings::StorageFiles storage;
            mutable std::filesystem::path path;
            mutable FILETIME written{};
            mutable std::optional<asi_settings::CfgFile> cfg;

            mutable ULONGLONG checked = 0;

            const asi_settings::CfgFile* Read() const
            {
                // Called per setting and frame: look at the files at most four times a second
                if (checked && GetTickCount64() - checked < 250) return cfg ? &*cfg : nullptr;
                checked = GetTickCount64();
                auto newest = asi_settings::NewestCfg(storage);
                WIN32_FILE_ATTRIBUTE_DATA data{};
                if (newest.empty() || !GetFileAttributesExW(newest.c_str(), GetFileExInfoStandard, &data)) { cfg.reset(); return nullptr; }
                if (!cfg || newest != path || CompareFileTime(&data.ftLastWriteTime, &written) != 0)
                {
                    path = newest; written = data.ftLastWriteTime;
                    auto text = asi_settings::ReadFileText(newest);
                    if (text) cfg = asi_settings::ParseCfg(*text); else cfg.reset();
                }
                return cfg ? &*cfg : nullptr;
            }
        };
        std::vector<StoredFile> files;

    public:
        std::vector<asi_settings::LoadedPlugin> plugins;
        std::string language = "en", message;
        std::set<std::string> restartChanges;

        static bool Read(const AsiSettingsApi* api, const std::string& id, std::string& value)
        {
            if (!OVERLAY_HAS(api, Get)) return false;
            return asi_settings::detail::CallText([&](char* b, uint32_t n) { return api->Get(id.c_str(), b, n); }, value) >= 0;
        }

        void Discover(HMODULE host, std::string fallback)
        {
            plugins = asi_settings::FindLoadedPlugins(host, fallback);
            // Where each plugin keeps its settings file, for the stored values (Stored)
            files.assign(plugins.size(), {});
            wchar_t path[MAX_PATH * 4] = {};
            GetModuleFileNameW(nullptr, path, DWORD(std::size(path)));
            asi_settings::Locations at;
            at.exe = path;
            for (size_t i = 0; i < plugins.size(); ++i)
            {
                GetModuleFileNameW(plugins[i].module, path, DWORD(std::size(path)));
                at.plugin = path;
                files[i].storage = asi_settings::ResolveStorageFiles(plugins[i].file.description, at);
            }
            for (auto& p : plugins)
            {
                if (p.module != host) continue;
                std::string override;
                if (Read(p.api, "MAIN.TextLanguage", override) && !override.empty() && override != "auto") fallback = override;
            }
            SetLanguage(fallback);
        }

        void SetLanguage(const std::string& tag)
        {
            language = tag;
            for (auto& p : plugins) p.file.texts.Select(tag);
        }

        // Discover resolves the files; hosts that fill `plugins` themselves (and tests) set them here
        void UseStorage(size_t index, asi_settings::StorageFiles storage)
        {
            if (files.size() < plugins.size()) files.resize(plugins.size());
            if (index < files.size()) { files[index] = {}; files[index].storage = std::move(storage); }
        }

        // Where a plugin's settings file is (the newest of its locations); empty when unknown
        std::filesystem::path SettingsFile(size_t index) const
        {
            return index < files.size() ? asi_settings::NewestCfg(files[index].storage) : std::filesystem::path();
        }

        // The player's choice of a setting (SPEC.md, Availability): Get returns the value in effect, which differs
        // when the choice can't be used now (DLAA without its DLLs runs as SMAA). The runtime interface has no call
        // for the choice, so it is read from the plugin's settings file, read-only, as editors do; the plugin wrote
        // it. Settings not in the file (or not stored in a cfg) fall back to the value in effect.
        bool Stored(size_t index, const asi_settings::Setting& s, std::string& value) const
        {
            if (index < files.size() && s.storage == "cfg")
                if (auto cfg = files[index].Read())
                {
                    const std::string* text = cfg->Find(s.section, s.key);
                    for (size_t i = 0; !text && i < s.aliases.size(); ++i)
                        if (auto dot = s.aliases[i].find('.'); dot != std::string::npos)
                            text = cfg->Find(s.aliases[i].substr(0, dot), s.aliases[i].substr(dot + 1));
                    asi_settings::Slot slot;
                    slot.setting = &s;
                    if (text && asi_settings::ParseValue(slot, *text, true)) { value = asi_settings::FormatValue(slot); return true; }
                }
            return Read(plugins[index].api, s.id, value);
        }

        // Values in effect (stored = false; for conditions and controls) or the player's choices (for presets)
        std::vector<asi_settings::Slot> Snapshot(size_t index, bool stored = false) const
        {
            std::vector<asi_settings::Slot> values;
            for (auto& s : plugins[index].file.description.settings)
            {
                if (!s.HasValue()) continue;
                std::string value;
                if (!(stored ? Stored(index, s, value) : Read(plugins[index].api, s.id, value))) continue;
                asi_settings::Slot slot;
                slot.setting = &s;
                if (asi_settings::ParseValue(slot, value, false)) values.push_back(std::move(slot));
            }
            return values;
        }

        static bool Condition(const std::optional<asi_settings::Condition>& condition, const std::vector<asi_settings::Slot>& values)
        {
            return !condition || asi_settings::Evaluate(*condition, [&](std::string_view id) -> const asi_settings::Slot*
            {
                for (auto& v : values) if (asi_settings::text::IEquals(v.setting->id, id)) return &v;
                return nullptr;
            });
        }

        static bool Hidden(const AsiSettingsApi* api, const asi_settings::Setting& s)
        {
            if (!OVERLAY_HAS(api, GetState)) return false;
            char reason[4097]{};
            auto state = api->GetState(s.id.c_str(), reason, sizeof(reason));
            return state >= 0 && (state & ASI_SETTINGS_STATE_HIDDEN);
        }

        static std::vector<asi_settings::Labelled> Choices(const AsiSettingsApi* api, const asi_settings::Setting& s)
        {
            // Without a runtime list, a choice's special values join its dropdown (no separate list is drawn).
            auto described = s.choices;
            if (s.type == asi_settings::Type::Choice) described.insert(described.end(), s.special.begin(), s.special.end());
            if (!OVERLAY_HAS(api, GetChoices)) return described;
            std::string source;
            auto result = asi_settings::detail::CallText([&](char* b, uint32_t n) { return api->GetChoices(s.id.c_str(), b, n); }, source);
            if (result < 0) return s.dynamic ? std::vector<asi_settings::Labelled>{} : described;
            asi_settings::json::Value array;
            if (!asi_settings::json::Parse(source, array) || !array.IsArray()) return {};
            std::vector<asi_settings::Labelled> choices;
            for (auto& item : array.items)
            {
                asi_settings::Labelled choice;
                if (item.IsObject())
                {
                    auto value = item.Find("value");
                    if (!value) continue;
                    choice.value = *value;
                    if (auto label = item.Find("label"); label && label->IsString()) choice.label = label->string;
                }
                else choice.value = item;
                // Runtime lists may return special values (e.g. a debug view) without labels.
                if (choice.label.empty())
                {
                    for (auto list : { &s.choices, &s.special, &s.suggestions })
                        for (auto& defined : *list)
                            if (choice.label.empty() && asi_settings::detail::JsonToText(defined.value) == asi_settings::detail::JsonToText(choice.value)) choice.label = defined.label;
                }
                choices.push_back(std::move(choice));
            }
            return choices;
        }

        // Every setting the overlay shows (it's a developer menu: all tiers, file-only ones too), in the hub's order
        std::vector<PageView> Layout(size_t index) const
        {
            auto& plugin = plugins[index];
            auto& d = plugin.file.description;
            std::vector<PageView> pages;
            for (auto& page : d.pages)
                pages.push_back({ page.id, page.title.empty() ? page.id : plugin.file.texts.Resolve(page.title), Tier::Menu, {} });
            if (pages.empty())
                pages.push_back({ "", "Settings", Tier::Menu, {} });
            PageView advanced{ "advanced", "Advanced", Tier::Advanced, {} }, compatibility{ "compatibility", "Compatibility", Tier::Compatibility, {} };
            std::vector<const asi_settings::Setting*> ordered;
            for (auto& s : d.settings)
                ordered.push_back(&s);
            std::stable_sort(ordered.begin(), ordered.end(), [](auto a, auto b) { return a->order < b->order; });
            for (auto s : ordered)
            {
                if (s->visibility == "none")
                    continue;
                if (s->compatibility || !s->InMenu())
                {
                    auto& groups = (s->compatibility ? compatibility : advanced).groups;
                    auto it = std::find_if(groups.begin(), groups.end(), [&](auto& g) { return asi_settings::text::IEquals(g.title, s->section); });
                    if (it == groups.end())
                        it = groups.insert(groups.end(), { s->section, {} });
                    it->settings.push_back(s);
                    continue;
                }
                size_t page = 0;
                for (size_t p = 0; p < d.pages.size(); ++p)
                    if (d.pages[p].id == s->page)
                        page = p;
                // Settings of a group are shown together, where the group's first setting is
                auto& groups = pages[page].groups;
                auto title = plugin.file.texts.Resolve(s->group);
                auto it = std::find_if(groups.begin(), groups.end(), [&](auto& g) { return g.title == title; });
                if (it == groups.end() || (title.empty() && std::next(it) != groups.end()))
                    it = groups.insert(groups.end(), { title, {} });
                it->settings.push_back(s);
            }
            std::erase_if(pages, [](auto& p) { return p.groups.empty(); });
            for (auto tier : { &advanced, &compatibility })
            {
                if (tier->groups.empty())
                    continue;
                // A menu page of the same id would make the tier's page unreachable in the tree
                if (std::any_of(pages.begin(), pages.end(), [&](auto& p) { return p.id == tier->id; }))
                    tier->id += ".tier";
                pages.push_back(std::move(*tier));
            }
            return pages;
        }

        // Search: the label (in the selected language and in English) or the id, case-insensitive
        bool Matches(size_t index, const asi_settings::Setting& s, std::string_view query) const
        {
            if (query.empty())
                return true;
            auto lower = asi_settings::text::ToLower(std::string(query));
            auto has = [&](const std::string& text) { return asi_settings::text::ToLower(text).find(lower) != std::string::npos; };
            return has(s.id) || has(plugins[index].file.texts.Resolve(s.label)) || has(s.label);
        }

        // Whether a value is the setting's default
        static bool IsDefault(const asi_settings::Setting& s, const std::string& value)
        {
            return asi_settings::detail::JsonEquals(s.defaultValue, value, !s.StringValued());
        }

        bool Set(size_t index, const asi_settings::Setting& s, const std::string& value)
        {
            auto api = plugins[index].api;
            auto result = OVERLAY_HAS(api, Set) ? api->Set(s.id.c_str(), value.c_str()) : ASI_SETTINGS_UNSUPPORTED;
            if (result == ASI_SETTINGS_OK)
            {
                message.clear();
                // Refresh the saved choice on the next frame, including consecutive arrow presses.
                if (index < files.size()) files[index].checked = 0;
                if (s.apply == "restart") restartChanges.insert(plugins[index].file.id + ":" + s.id);
                return true;
            }
            message = plugins[index].file.texts.Resolve(s.label) + ": " +
                (result == ASI_SETTINGS_NOT_NOW ? "Cannot be used now." : result == ASI_SETTINGS_INVALID_VALUE ? "Invalid value." : "The plugin refused this change.");
            return false;
        }

        // Readable value for change lists: On/Off and choice labels instead of raw numbers.
        std::string Display(size_t index, const asi_settings::Setting& s, const std::string& value) const
        {
            auto& texts = plugins[index].file.texts;
            if (s.type == asi_settings::Type::Bool)
            {
                int b = 0;
                if (asi_settings::detail::ParseBool(value, b)) return b ? "On" : "Off";
            }
            for (auto list : { &s.choices, &s.special, &s.suggestions })
                for (auto& c : *list)
                    if (!c.label.empty() && asi_settings::detail::JsonEquals(c.value, value, !s.StringValued())) return texts.Resolve(c.label);
            return value.empty() ? "\"\"" : value + (s.unit.empty() ? "" : " " + s.unit);
        }

        // The plugin's preset from the player's choices: the first that matches (vanilla, recommended, enhanced), as
        // the hub and the game menus show it, or Custom; nullopt when no setting takes part in presets
        std::optional<asi_settings::Preset> CurrentPreset(size_t index) const
        {
            auto values = Snapshot(index, true);
            if (std::none_of(values.begin(), values.end(), [](auto& slot) { return slot.setting->InPresets(); })) return std::nullopt;
            return asi_settings::CurrentPreset(values);
        }

        std::vector<Change> PresetChanges(int preset, int onlyPlugin = -1) const
        {
            std::vector<Change> changes;
            for (size_t i = 0; i < plugins.size(); ++i)
            {
                if (onlyPlugin >= 0 && i != size_t(onlyPlugin)) continue;
                auto& p = plugins[i];
                for (auto& s : p.file.description.settings)
                {
                    if (!s.InPresets()) continue;
                    // From the player's choice, as the plugin's own preset compares; the value in effect only as a note
                    std::string before, running;
                    if (!Stored(i, s, before)) continue;
                    auto after = asi_settings::detail::JsonToText((*s.presets)[preset]);
                    if (asi_settings::detail::JsonEquals((*s.presets)[preset], before, !s.StringValued())) continue;
                    auto beforeText = Display(i, s, before);
                    if (Read(p.api, s.id, running) && Display(i, s, running) != beforeText)
                        beforeText += " (running: " + Display(i, s, running) + ")";
                    changes.push_back({ i, s.id, p.file.texts.Resolve(s.label), before, after, p.file.texts.Resolve(s.description), s.apply == "restart",
                        beforeText, Display(i, s, after) });
                }
            }
            return changes;
        }

        std::vector<Change> ResetChanges(int plugin = -1, const PageView* page = nullptr) const
        {
            std::vector<Change> changes;
            for (size_t i = 0; i < plugins.size(); ++i)
            {
                if (plugin >= 0 && i != size_t(plugin)) continue;
                auto& p = plugins[i];
                auto values = Snapshot(i);
                auto add = [&](const asi_settings::Setting& s)
                {
                    if (!s.HasValue() || s.visibility == "file" || Hidden(p.api, s) ||
                        !Condition(s.visibleIf, values) || !Condition(s.enabledIf, values)) return;
                    std::string before, running;
                    if (!Read(p.api, s.id, running) || !Stored(i, s, before) || IsDefault(s, before)) return;
                    auto after = asi_settings::detail::JsonToText(s.defaultValue);
                    auto from = Display(i, s, before);
                    if (from != Display(i, s, running)) from += " (running: " + Display(i, s, running) + ")";
                    changes.push_back({ i, s.id, p.file.texts.Resolve(s.label), before, after,
                        p.file.texts.Resolve(s.description), s.apply == "restart", from, Display(i, s, after) });
                };
                if (page)
                {
                    for (auto& group : page->groups) for (auto setting : group.settings) add(*setting);
                }
                else for (auto& setting : p.file.description.settings) add(setting);
            }
            return changes;
        }

        void Apply(const std::vector<Change>& changes)
        {
            std::string errors;
            for (auto& change : changes)
                if (auto s = plugins[change.plugin].file.description.Find(change.id); s && !Set(change.plugin, *s, change.after)) errors += message + "\n";
            message = errors;
        }
    };
}
