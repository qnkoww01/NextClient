#include "ExtraServers.h"

#include <algorithm>
#include <charconv>
#include <cstddef>

namespace
{
    std::string_view Trim(std::string_view s)
    {
        while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r'))
            s.remove_prefix(1);

        while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r'))
            s.remove_suffix(1);

        return s;
    }

    bool ParseNumber(std::string_view s, unsigned max, unsigned& out)
    {
        if (s.empty() || s.size() > 5)
            return false;

        unsigned value = 0;
        auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), value);

        if (ec != std::errc{} || end != s.data() + s.size() || value > max)
            return false;

        out = value;
        return true;
    }

    bool ParseLine(std::string_view line, ExtraServerAddress& out)
    {
        std::string_view host = line;
        unsigned port = kDefaultExtraServerPort;

        if (auto colon = line.find(':'); colon != std::string_view::npos)
        {
            host = Trim(line.substr(0, colon));

            if (!ParseNumber(Trim(line.substr(colon + 1)), 65535, port) || port == 0)
                return false;
        }

        uint32_t ip = 0;

        for (int octet = 0; octet < 4; octet++)
        {
            std::string_view part = host;

            if (octet < 3)
            {
                auto dot = host.find('.');

                if (dot == std::string_view::npos)
                    return false;

                part = host.substr(0, dot);
                host.remove_prefix(dot + 1);
            }

            unsigned value = 0;

            if (!ParseNumber(part, 255, value))
                return false;

            ip = (ip << 8) | value;
        }

        out = {ip, static_cast<uint16_t>(port)};
        return true;
    }

    void AddUnique(std::vector<ExtraServerAddress>& list, const ExtraServerAddress& address)
    {
        if (std::find(list.begin(), list.end(), address) == list.end())
            list.push_back(address);
    }
}

const std::vector<ExtraServerAddress>& BuiltInExtraServers()
{
    static const std::vector<ExtraServerAddress> servers = {
        {(45u << 24) | (148u << 16) | (118u << 8) | 61u, 7131},    // 45.148.118.61:7131
        {(45u << 24) | (144u << 16) | (155u << 8) | 14u, 27015},   // 45.144.155.14:27015
        {(37u << 24) | (59u << 16) | (149u << 8) | 22u, 27015},    // 37.59.149.22:27015
    };

    return servers;
}

std::vector<ExtraServerAddress> ParseExtraServers(std::string_view text)
{
    std::vector<ExtraServerAddress> result;

    while (!text.empty())
    {
        auto end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);

        if (auto comment = line.find("//"); comment != std::string_view::npos)
            line = line.substr(0, comment);

        if (auto comment = line.find('#'); comment != std::string_view::npos)
            line = line.substr(0, comment);

        line = Trim(line);

        if (line.empty())
            continue;

        ExtraServerAddress address{};

        if (ParseLine(line, address))
            AddUnique(result, address);
    }

    return result;
}

std::vector<ExtraServerAddress> MergeExtraServers(std::string_view file_text)
{
    std::vector<ExtraServerAddress> result;

    for (const auto& address : BuiltInExtraServers())
        AddUnique(result, address);

    for (const auto& address : ParseExtraServers(file_text))
        AddUnique(result, address);

    return result;
}
