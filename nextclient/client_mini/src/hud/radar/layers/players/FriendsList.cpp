#include "FriendsList.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <system_error>
#include <vector>

namespace
{
    constexpr const char* kDataFile = "cstrike\\cyber_friends_data.txt";
    constexpr auto kCheckInterval = std::chrono::seconds(2);

    std::vector<std::string> SplitTabs(const std::string& line)
    {
        std::vector<std::string> out;
        size_t start = 0;
        while (true)
        {
            size_t tab = line.find('\t', start);
            if (tab == std::string::npos)
            {
                out.push_back(line.substr(start));
                break;
            }
            out.push_back(line.substr(start, tab - start));
            start = tab + 1;
        }
        return out;
    }
} // namespace

std::string FriendsList::Normalize(const std::string& s)
{
    // Same rules friends.js applies to a nickname (cleanNick): control characters are dropped,
    // runs of spaces collapse to one, both ends are trimmed. Applied to the game name too,
    // so "A  B " in the game still matches "A B" stored on the server. Then ASCII lowercase
    // (UTF-8 bytes above 0x7F stay untouched).
    std::string r;
    r.reserve(s.size());
    bool pending_space = false;
    for (unsigned char uc : s)
    {
        if (uc < 0x20 && uc != ' ')
            continue; // control char (tab, newline, ...)
        if (uc == 0x7F)
            continue;
        if (uc == ' ')
        {
            pending_space = !r.empty();
            continue;
        }
        if (pending_space)
        {
            r.push_back(' ');
            pending_space = false;
        }
        char c = static_cast<char>(uc);
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
        r.push_back(c);
    }
    return r;
}

std::unordered_set<std::string> FriendsList::Parse(const std::string& raw, bool& complete)
{
    std::unordered_set<std::string> result;
    complete = false;

    std::istringstream in(raw);
    std::string line;
    while (std::getline(in, line))
    {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
            line.pop_back();
        if (line.empty())
            continue;

        std::vector<std::string> p = SplitTabs(line);
        if (p[0] == "end")
        {
            complete = true;
        }
        else if (p[0] == "f" && p.size() >= 3)
        {
            std::string nick = Normalize(p[2]);
            if (!nick.empty())
                result.insert(std::move(nick));
        }
    }
    return result;
}

void FriendsList::Update()
{
    auto now = std::chrono::steady_clock::now();
    if (now < next_check_)
        return;
    next_check_ = now + kCheckInterval;

    std::error_code ec;
    auto write_time = std::filesystem::last_write_time(kDataFile, ec);
    if (ec)
        return; // no launcher file: keep what we have
    auto size = std::filesystem::file_size(kDataFile, ec);
    if (ec)
        return;
    if (write_time == last_write_ && size == last_size_)
        return;

    std::ifstream f(kDataFile, std::ios::binary);
    if (!f)
        return;
    std::stringstream buf;
    buf << f.rdbuf();

    bool complete = false;
    auto parsed = Parse(buf.str(), complete);
    if (!complete)
        return; // launcher is mid-write, retry next time

    nicks_ = std::move(parsed);
    last_write_ = write_time;
    last_size_ = size;
}

bool FriendsList::IsFriend(const char* player_name) const
{
    if (!player_name || !player_name[0] || nicks_.empty())
        return false;
    return nicks_.count(Normalize(player_name)) != 0;
}
