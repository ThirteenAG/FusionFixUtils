#pragma once
#ifdef ASI_OVERLAY
#include "Source.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <deque>
#include <mutex>
#include <unordered_map>

namespace asi_overlay::shaders
{
    struct Shader
    {
        bool pixel{};
        uintptr_t original{}, replacement{};
        Code code, declaration;
        DWORD usage{};
        std::string hash, message, profile, layout;

        std::string Target() const
        {
            return profile.empty() ? Profile(code.front()) : profile;
        }
        Source applied;
        unsigned draws{}, last{};
        bool hidden{}, deleted{};
        Microsoft::WRL::ComPtr<IUnknown> retained;
        std::vector<std::pair<UINT, std::array<float, 4>>> constants;

        // Only sample literal float registers. Relative indexing requires the address at execution.
        void Inspect(std::string_view assembly)
        {
            constants.clear();
            for (std::string_view line{ assembly }; !line.empty();)
            {
                auto end = line.find('\n');
                auto instruction = line.substr(0, end);
                line.remove_prefix(end == line.npos ? line.size() : end + 1);
                instruction = instruction.substr(0, instruction.find("//"));
                for (auto pos = instruction.find('c'); pos != instruction.npos; pos = instruction.find('c', pos + 1))
                {
                    UINT reg{};
                    if (std::from_chars(instruction.data() + pos + 1, instruction.data() + instruction.size(), reg).ec == std::errc{} &&
                        std::none_of(constants.begin(), constants.end(), [reg](auto& entry) { return entry.first == reg; }))
                        constants.emplace_back(reg, std::array<float, 4>{});
                }
            }
        }
    };

    struct Catalog
    {
        std::recursive_mutex mutex;
        std::deque<Shader> entries;
        std::unordered_map<uintptr_t, Shader*> objects[2];
        Shader* selected{};
        std::atomic<bool> watching{};
        fs::path folder{ Folder() };
        bool overrides{};

        Catalog()
        {
            std::error_code ec;
            overrides = fs::is_directory(folder, ec);
        }

        Shader* Find(bool pixel, uintptr_t key)
        {
            auto& stage = objects[pixel];
            auto it = stage.find(key);
            return it == stage.end() ? nullptr : it->second;
        }

        void Frame()
        {
            std::lock_guard lock(mutex);
            for (auto& s : entries)
            {
                s.last = s.draws;
                s.draws = 0;
            }
        }
    };
}
#endif
