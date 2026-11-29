// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "mod_config.h"

#include <android/log.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

#define LOG_ERROR(...) __android_log_print(ANDROID_LOG_ERROR, "UE4SS_Mods", __VA_ARGS__)

namespace RC::Android
{
    namespace
    {
        auto readText(const int& directory, const char* path, std::string& text) -> bool
        {
            const int fd = openat(directory, path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
            struct stat info{};
            if (fd < 0 || fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) ||
                info.st_size <= 0 || info.st_size > 64 * 1024)
            {
                if (fd >= 0) close(fd);
                return false;
            }

            text.clear();
            char buffer[4096];
            for (;;)
            {
                const auto count = TEMP_FAILURE_RETRY(read(fd, buffer, sizeof(buffer)));
                if (count <= 0 || text.size() + static_cast<size_t>(count) > 64 * 1024)
                {
                    close(fd);
                    return count == 0 && !text.empty();
                }
                text.append(buffer, static_cast<size_t>(count));
            }
        }

        auto trim(const std::string& text) -> std::string
        {
            const auto start = text.find_first_not_of(" \t\r");
            if (start == std::string::npos) return {};
            return text.substr(start, text.find_last_not_of(" \t\r") - start + 1);
        }

        auto readModConfigs(const int& mods, ModConfig& config) -> bool
        {
            constexpr char path[] = "Mods/mods.txt";
            std::string text;
            if (!readText(mods, "mods.txt", text))
            {
                LOG_ERROR("M9_CONFIG_ERROR path=%s reason=read_failed", path);
                return false;
            }

            ModConfig parsed;
            std::vector<std::string> names;
            bool hasUnload = false;
            std::istringstream input(text);
            std::string line;
            for (unsigned number = 1; std::getline(input, line); ++number)
            {
                line = trim(line);
                if (line.empty() || line[0] == '#') continue;
                const auto separator = line.find('=');
                const auto key = trim(line.substr(0, separator));
                const auto value = separator == std::string::npos ? std::string{} : trim(line.substr(separator + 1));
                if (key == "UnloadAfterTicks")
                {
                    if (!hasUnload && !value.empty() && value.size() <= 5 &&
                        value.find_first_not_of("0123456789") == std::string::npos)
                    {
                        parsed.m_unloadAfterTicks = static_cast<unsigned>(std::stoul(value));
                        hasUnload = true;
                        continue;
                    }
                }
                else if (key == "Mod")
                {
                    if (!value.empty() && value.size() <= 64 && names.size() < 16 &&
                        value.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") ==
                            std::string::npos)
                    {
                        bool duplicate = false;
                        for (const auto& name : names)
                            if (name == value) duplicate = true;
                        if (!duplicate)
                        {
                            names.push_back(value);
                            continue;
                        }
                    }
                }
                else
                {
                    LOG_ERROR("M9_CONFIG_ERROR path=%s line=%u option=%s reason=not_implemented",
                        path, number, key.c_str());
                    return false;
                }
                LOG_ERROR("M9_CONFIG_ERROR path=%s line=%u option=%s reason=invalid_value", path, number, key.c_str());
                return false;
            }

            for (const auto& name : names)
            {
                ModSource source{ name, "Mods/" + name + "/Scripts/main.lua", {} };
                const int mod = openat(mods, name.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
                const int scripts = mod < 0 ? -1 :
                    openat(mod, "Scripts", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
                if (mod >= 0) close(mod);
                const bool loaded = scripts >= 0 && readText(scripts, "main.lua", source.m_script);
                if (scripts >= 0) close(scripts);
                if (loaded) parsed.m_mods.push_back(std::move(source));
                else LOG_ERROR("M9_MOD_ERROR mod=%s path=%s phase=read reason=read_failed",
                    name.c_str(), source.m_path.c_str());
            }
            config = std::move(parsed);
            return !config.m_mods.empty();
        }
    }

    auto readModConfig(const int& directory, ModConfig& config) -> bool
    {
        const int mods = openat(directory, "Mods", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (mods < 0)
        {
            LOG_ERROR("M9_CONFIG_ERROR path=Mods reason=open_failed errno=%d", errno);
            return false;
        }
        const bool loaded = readModConfigs(mods, config);
        close(mods);
        return loaded;
    }
}
