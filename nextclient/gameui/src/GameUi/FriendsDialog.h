#ifndef GAMEUI_FRIENDSDIALOG_H
#define GAMEUI_FRIENDSDIALOG_H

#ifdef _WIN32
#pragma once
#endif

#include <chrono>
#include <string>
#include <vector>

#include <vgui_controls/Frame.h>

namespace vgui2
{
    class PropertySheet;
    class Label;
}

// Data written by CyberLauncher (cstrike\cyber_friends_data.txt)
struct FriendEntry
{
    std::string id;
    std::string nick;
    std::string ip;
    std::string map;
    std::string server_name;   // optional 10th field written by the launcher
    bool online = false;
    int players = 0;
    int max_players = 0;
    int minutes = 0;
};

struct RequestEntry
{
    std::string id;
    std::string nick;
};

struct GroupMember
{
    std::string id;
    std::string nick;
    bool online = false;
    bool owner = false;
};

struct GroupMsg
{
    std::string kind;    // "system" or a player message
    std::string prefix;  // "[Owner] ", "[Cyber-Devs] " ...
    std::string nick;
    std::string text;
};

struct FriendsData
{
    std::string my_id;
    std::string my_nick;
    std::string status;
    std::vector<FriendEntry> friends;
    std::vector<RequestEntry> incoming;   // requests sent TO me   -> "Invites" tab
    std::vector<RequestEntry> outgoing;   // requests I sent       -> "Pending" tab
    std::string group_id;                 // empty when not in a group chat
    bool group_owner = false;             // I own the group
    std::vector<GroupMember> group_members;
    std::vector<GroupMsg> group_msgs;
    long long group_seq = 0;              // number of the newest group message (for the unread counter)
    std::string my_server_ip;             // server I am on right now, empty in the menu ("Invite to Server")
    std::string my_server_name;
};

class CFriendsPage;

/**
*   In-game Friends window (tabs: Friends List | Group Chat | Add Friend | Invites | Pending).
*   It is only the UI: the real work is done by CyberLauncher, which exchanges text files with it.
*/
class CFriendsDialog : public vgui2::Frame
{
    DECLARE_CLASS_SIMPLE(CFriendsDialog, vgui2::Frame);

public:
    explicit CFriendsDialog(vgui2::Panel* parent);

    void Activate() override;
    void OnThink() override;

    // asks the launcher to do something: add / accept / decline / cancel / remove / refresh
    void SendCommand(const char* verb, const char* arg);
    // connect to a friend's server (the game is already running)
    void JoinServer(const std::string& ip);
    void SetStatus(const std::string& text);

    const FriendsData& Data() const { return data_; }

protected:
    void PerformLayout() override;
    void OnClose() override;

private:
    void PollData();
    void UpdateTabTitles();
    void UpdateGroupUnread();
    bool IsGroupTabActive();
    // tells CyberLauncher whether the Group Chat tab is on screen (no popups for messages you can already see)
    void WriteUiState(bool group_open);

    vgui2::PropertySheet* sheet_;
    vgui2::Label* status_label_;
    CFriendsPage* page_friends_;
    CFriendsPage* page_group_;
    CFriendsPage* page_add_;
    CFriendsPage* page_pending_;
    CFriendsPage* page_invites_;

    FriendsData data_;
    std::string last_raw_;
    std::string last_launcher_status_;
    std::chrono::steady_clock::time_point next_poll_{};

    // tab counters: Friends List (N) | Group Chat (N unread) | Invites (N) | Pending (N)
    int tab_counts_[5] = {-1, -1, -1, -1, -1};
    int group_unread_ = 0;
    long long group_seen_seq_ = -1;
    std::string group_seen_gid_;
    bool ui_group_open_ = false;
    std::chrono::steady_clock::time_point next_ui_write_{};
};

#endif // GAMEUI_FRIENDSDIALOG_H
