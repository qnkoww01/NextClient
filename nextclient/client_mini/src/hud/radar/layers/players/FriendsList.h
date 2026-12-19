#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_set>

// Friend nicknames written by CyberLauncher into cstrike\cyber_friends_data.txt
// (the same file the in-game Friends window reads). Only used to recolor markers the
// radar already draws: it never decides who is visible.
class FriendsList
{
public:
    // Cheap: touches the disk at most every couple of seconds.
    void Update();
    bool IsFriend(const char* player_name) const;

private:
    static std::string Normalize(const std::string& s);
    static std::unordered_set<std::string> Parse(const std::string& raw, bool& complete);

    std::unordered_set<std::string> nicks_;
    std::chrono::steady_clock::time_point next_check_{};
    std::filesystem::file_time_type last_write_{};
    std::uintmax_t last_size_ = static_cast<std::uintmax_t>(-1);
};
