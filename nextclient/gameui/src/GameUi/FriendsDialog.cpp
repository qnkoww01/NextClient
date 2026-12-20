#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>

#include <KeyValues.h>
#include <vgui_controls/Button.h>
#include <vgui_controls/Controls.h>
#include <vgui_controls/Label.h>
#include <vgui_controls/ListPanel.h>
#include <vgui_controls/PropertyPage.h>
#include <vgui_controls/PropertySheet.h>
#include <vgui_controls/QueryBox.h>
#include <vgui_controls/RichText.h>
#include <vgui_controls/Frame.h>
#include <vgui_controls/TextEntry.h>

#include "GameUi.h"
#include "FriendsDialog.h"

// prevent windows macros from messing with the classes
#undef PostMessage
#undef MessageBox

namespace
{
    constexpr const char* kDataFile = "cstrike\\cyber_friends_data.txt";
    constexpr const char* kCmdFile = "cstrike\\cyber_friends_cmd.txt";
    constexpr const char* kUiFile = "cstrike\\cyber_friends_ui.txt";   // read by CyberLauncher (is the Group Chat tab open?)

    std::vector<std::string> SplitTabs(const std::string& line)
    {
        std::vector<std::string> parts;
        size_t start = 0;
        while (true)
        {
            size_t pos = line.find('\t', start);
            if (pos == std::string::npos)
            {
                parts.push_back(line.substr(start));
                break;
            }
            parts.push_back(line.substr(start, pos - start));
            start = pos + 1;
        }
        return parts;
    }

    int ToInt(const std::string& s)
    {
        return static_cast<int>(std::strtol(s.c_str(), nullptr, 10));
    }

    long long ToInt64(const std::string& s)
    {
        return std::strtoll(s.c_str(), nullptr, 10);
    }

    // 1..100 are shown as they are, then "+100", "+1k", "+10k", "+100k", "+500k", "+1m"
    std::string FormatCount(int n)
    {
        struct Step
        {
            int above;
            const char* text;
        };
        static const Step steps[] = {
            {1000000, "+1m"}, {500000, "+500k"}, {100000, "+100k"}, {10000, "+10k"}, {1000, "+1k"}, {100, "+100"},
        };
        for (const Step& s : steps)
        {
            if (n > s.above)
                return s.text;
        }
        return std::to_string(n);
    }

    bool ReadWholeFile(const char* path, std::string& out)
    {
        std::ifstream f(path, std::ios::binary);
        if (!f)
            return false;
        out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
        return true;
    }

    // Returns false when the file is incomplete (the launcher writes "end" as the last line).
    bool ParseData(const std::string& raw, FriendsData& out)
    {
        FriendsData data;
        bool complete = false;

        size_t pos = 0;
        while (pos <= raw.size())
        {
            size_t nl = raw.find('\n', pos);
            std::string line = raw.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
            pos = (nl == std::string::npos) ? raw.size() + 1 : nl + 1;

            while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
                line.pop_back();
            if (line.empty())
                continue;

            std::vector<std::string> p = SplitTabs(line);
            const std::string& tag = p[0];

            if (tag == "end")
            {
                complete = true;
            }
            else if (tag == "me" && p.size() >= 3)
            {
                data.my_id = p[1];
                data.my_nick = p[2];
            }
            else if (tag == "status" && p.size() >= 2)
            {
                data.status = p[1];
            }
            else if (tag == "f" && p.size() >= 9)
            {
                FriendEntry f;
                f.id = p[1];
                f.nick = p[2];
                f.online = p[3] == "1";
                f.ip = p[4];
                f.map = p[5];
                f.players = ToInt(p[6]);
                f.max_players = ToInt(p[7]);
                f.minutes = ToInt(p[8]);
                if (p.size() >= 10)
                    f.server_name = p[9];
                data.friends.push_back(f);
            }
            else if (tag == "srv" && p.size() >= 2)
            {
                data.my_server_ip = p[1];
                if (p.size() >= 3)
                    data.my_server_name = p[2];
            }
            else if (tag == "gseq" && p.size() >= 2)
            {
                data.group_seq = ToInt64(p[1]);
            }
            else if (tag == "gid" && p.size() >= 2)
            {
                data.group_id = p[1];
            }
            else if (tag == "gme" && p.size() >= 2)
            {
                data.group_owner = p[1] == "1";
            }
            else if (tag == "gm" && p.size() >= 5)
            {
                GroupMember m;
                m.id = p[1];
                m.nick = p[2];
                m.online = p[3] == "1";
                m.owner = p[4] == "1";
                data.group_members.push_back(m);
            }
            else if (tag == "gmsg" && p.size() >= 5)
            {
                GroupMsg m;
                m.kind = p[1];
                m.prefix = p[2];
                m.nick = p[3];
                m.text = p[4];
                data.group_msgs.push_back(m);
            }
            else if ((tag == "in" || tag == "out") && p.size() >= 3)
            {
                RequestEntry r;
                r.id = p[1];
                r.nick = p[2];
                if (tag == "in")
                    data.incoming.push_back(r);
                else
                    data.outgoing.push_back(r);
            }
        }

        if (!complete)
            return false;

        out = data;
        return true;
    }

    // first 10 characters of the server name, the rest becomes "..." (never cuts a UTF-8 character)
    std::string ShortName(const std::string& name)
    {
        constexpr size_t kMax = 10;
        size_t chars = 0;
        size_t i = 0;
        while (i < name.size())
        {
            if ((static_cast<unsigned char>(name[i]) & 0xC0) != 0x80)
            {
                if (chars == kMax)
                    return name.substr(0, i) + "...";
                chars++;
            }
            i++;
        }
        return name;
    }

    std::string Trim(const std::string& s)
    {
        size_t b = 0;
        size_t e = s.size();
        while (b < e && std::isspace(static_cast<unsigned char>(s[b])))
            b++;
        while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1])))
            e--;
        return s.substr(b, e - b);
    }
} // namespace

//-----------------------------------------------------------------------------
// Group Chat helpers
//-----------------------------------------------------------------------------

// chat input: Enter sends
class CGroupInput : public vgui2::TextEntry
{
    DECLARE_CLASS_SIMPLE(CGroupInput, vgui2::TextEntry);

public:
    CGroupInput(vgui2::Panel* parent, const char* name) : BaseClass(parent, name) {}

    void OnKeyCodeTyped(vgui2::KeyCode code) override
    {
        if (code == vgui2::KEY_ENTER || code == vgui2::KEY_PAD_ENTER)
            PostActionSignal(new KeyValues("Command", "command", "gsend"));
        else
            BaseClass::OnKeyCodeTyped(code);
    }
};

// list that reports a double click as the command "pick"
class CPickList : public vgui2::ListPanel
{
    DECLARE_CLASS_SIMPLE(CPickList, vgui2::ListPanel);

public:
    CPickList(vgui2::Panel* parent, const char* name) : BaseClass(parent, name) {}

    void OnMouseDoublePressed(vgui2::MouseCode code) override
    {
        BaseClass::OnMouseDoublePressed(code);
        if (code == vgui2::MOUSE_LEFT && GetSelectedItemsCount() > 0)
            PostActionSignal(new KeyValues("Command", "command", "pick"));
    }
};

// "Add Friend to Group Chat" / "Kick Players": pick from the list (double click) or type a nickname / ID
class CGroupPickDialog : public vgui2::Frame
{
    DECLARE_CLASS_SIMPLE(CGroupPickDialog, vgui2::Frame);

public:
    CGroupPickDialog(CFriendsDialog* dialog, bool kick)
        : BaseClass(dialog, "GroupPickDialog", true),
          dialog_(dialog),
          kick_(kick),
          list_(nullptr),
          entry_(nullptr),
          typed_label_(nullptr),
          action_(nullptr),
          close_(nullptr)
    {
        SetTitle(kick ? "Kick Players" : "Add Friend to Group Chat", true);
        SetSizeable(false);
        SetDeleteSelfOnClose(true);
        SetSize(400, kick ? 300 : 360);

        list_ = new CPickList(this, "PickList");
        list_->AddActionSignalTarget(this);
        list_->AddColumnHeader(0, "Name", "Name", 280);
        list_->AddColumnHeader(1, "Status", "Status", 90);
        list_->SetEmptyListText(kick ? "Nobody to kick." : "No friends to add.");

        const FriendsData& data = dialog->Data();
        if (kick)
        {
            for (const GroupMember& m : data.group_members)
            {
                if (m.owner || m.id == data.my_id)
                    continue;
                AddRow(m.nick, m.online, m.id);
            }
        }
        else
        {
            for (const FriendEntry& f : data.friends)
            {
                bool in_group = false;
                for (const GroupMember& m : data.group_members)
                {
                    if (m.id == f.id)
                        in_group = true;
                }
                if (!in_group)
                    AddRow(f.nick, f.online, f.id);
            }
            typed_label_ = new vgui2::Label(this, "TypedLabel", "Or type a nickname / 10-digit ID:");
            entry_ = new vgui2::TextEntry(this, "TypedEntry");
        }

        action_ = new vgui2::Button(this, "ActionButton", kick ? "Kick" : "Add", this, "pick");
        close_ = new vgui2::Button(this, "CloseButton", "Close", this, "close");
        MoveToCenterOfScreen();
    }

    void OnCommand(const char* command) override
    {
        const std::string cmd = command ? command : "";

        if (cmd == "pick")
        {
            std::string id;
            if (list_->GetSelectedItemsCount() > 0)
            {
                KeyValues* kv = list_->GetItem(list_->GetSelectedItem(0));
                if (kv)
                    id = kv->GetString("id", "");
            }
            if (id.empty() && !kick_ && entry_)
            {
                char text[128];
                entry_->GetText(text, sizeof(text));
                id = Trim(text);
            }
            if (id.empty())
                return;
            dialog_->SendCommand(kick_ ? "g_kick" : "g_add", id.c_str());
            dialog_->SetStatus("Working...");
            Close();
        }
        else if (cmd == "close")
        {
            Close();
        }
        else
        {
            BaseClass::OnCommand(command);
        }
    }

protected:
    void PerformLayout() override
    {
        BaseClass::PerformLayout();

        int w = 0;
        int h = 0;
        GetSize(w, h);

        if (kick_)
        {
            list_->SetBounds(10, 34, w - 20, h - 34 - 50);
        }
        else
        {
            list_->SetBounds(10, 34, w - 20, h - 34 - 110);
            typed_label_->SetBounds(10, h - 100, w - 20, 20);
            entry_->SetBounds(10, h - 78, w - 20, 24);
        }
        action_->SetBounds(w - 220, h - 40, 100, 28);
        close_->SetBounds(w - 110, h - 40, 100, 28);
    }

private:
    void AddRow(const std::string& nick, bool online, const std::string& id)
    {
        KeyValues* kv = new KeyValues("row");
        kv->SetString("Name", nick.c_str());
        kv->SetString("Status", online ? "Online" : "Offline");
        kv->SetString("id", id.c_str());
        list_->AddItem(kv, 0, false, false);
    }

    CFriendsDialog* dialog_;
    bool kick_;
    CPickList* list_;
    vgui2::TextEntry* entry_;
    vgui2::Label* typed_label_;
    vgui2::Button* action_;
    vgui2::Button* close_;
};

//-----------------------------------------------------------------------------
// One tab of the Friends window
//-----------------------------------------------------------------------------
class CFriendsPage : public vgui2::PropertyPage
{
    DECLARE_CLASS_SIMPLE(CFriendsPage, vgui2::PropertyPage);

public:
    enum Kind
    {
        kFriends,
        kAdd,
        kPending,
        kInvites,
        kGroup
    };

    CFriendsPage(CFriendsDialog* dialog, Kind kind)
        : BaseClass(dialog, "FriendsPage"),
          dialog_(dialog),
          kind_(kind),
          list_(nullptr),
          button1_(nullptr),
          button2_(nullptr),
          entry_(nullptr),
          id_box_(nullptr),
          label1_(nullptr),
          label2_(nullptr)
    {
        if (kind_ == kGroup)
        {
            log_ = new vgui2::RichText(this, "GroupLog");
            group_input_ = new CGroupInput(this, "GroupInput");
            group_input_->SetMaximumCharCount(150);
            group_input_->AddActionSignalTarget(this);
            send_ = new vgui2::Button(this, "GroupSend", "Send", this, "gsend");

            list_ = new vgui2::ListPanel(this, "GroupMembers");
            list_->AddColumnHeader(0, "Name", "Members", 150);
            list_->SetEmptyListText("");

            button1_ = new vgui2::Button(this, "GroupMain", "Create Group", this, "gmain");
            button2_ = new vgui2::Button(this, "GroupAdd", "Add Friend to Group Chat", this, "gadd");
            kick_btn_ = new vgui2::Button(this, "GroupKick", "Kick Players", this, "gkick");
            label1_ = new vgui2::Label(this, "GroupIdLabel", "");
            button2_->SetVisible(false);
            kick_btn_->SetVisible(false);
            send_->SetEnabled(false);
            group_input_->SetEnabled(false);
            return;
        }

        if (kind_ == kAdd)
        {
            label1_ = new vgui2::Label(this, "IdLabel", "Your Friend ID (send it to your friends):");
            id_box_ = new vgui2::TextEntry(this, "IdBox");
            id_box_->SetEditable(false);
            label2_ = new vgui2::Label(this, "AddLabel", "Add a friend by nickname or 10-digit ID:");
            entry_ = new vgui2::TextEntry(this, "AddEntry");
            button1_ = new vgui2::Button(this, "AddButton", "Add Friend", this, "add");
            return;
        }

        list_ = new vgui2::ListPanel(this, "FriendsList");
        list_->AddActionSignalTarget(this);

        if (kind_ == kFriends)
        {
            list_->AddColumnHeader(0, "Name", "Name", 150);
            list_->AddColumnHeader(1, "Status", "Status", 70);
            list_->AddColumnHeader(2, "Server", "Server", 130);
            list_->AddColumnHeader(3, "Map", "Map", 100);
            list_->AddColumnHeader(4, "Players", "Players", 60);
            list_->SetEmptyListText("You have no friends yet. Use the Add Friend tab.");
            invite_btn_ = new vgui2::Button(this, "InviteButton", "Invite to Server", this, "invite");
            button1_ = new vgui2::Button(this, "JoinButton", "Join Server", this, "join");
            button2_ = new vgui2::Button(this, "RemoveButton", "Remove", this, "remove");
        }
        else if (kind_ == kPending)
        {
            list_->AddColumnHeader(0, "Name", "Name", 240);
            list_->AddColumnHeader(1, "Id", "Friend ID", 140);
            list_->SetEmptyListText("No requests sent.");
            button1_ = new vgui2::Button(this, "CancelButton", "Cancel Request", this, "cancel");
        }
        else
        {
            list_->AddColumnHeader(0, "Name", "Name", 240);
            list_->AddColumnHeader(1, "Id", "Friend ID", 140);
            list_->SetEmptyListText("No invites.");
            button1_ = new vgui2::Button(this, "AcceptButton", "Accept", this, "accept");
            button2_ = new vgui2::Button(this, "DeclineButton", "Decline", this, "decline");
        }
    }

    void Refresh(const FriendsData& data)
    {
        if (kind_ == kGroup)
        {
            RefreshGroup(data);
            return;
        }

        if (kind_ == kAdd)
        {
            id_box_->SetText(data.my_id.empty() ? "registering..." : data.my_id.c_str());
            return;
        }

        const std::string selected = SelectedId();
        list_->DeleteAllItems();
        int selected_item = -1;

        if (kind_ == kFriends)
        {
            for (const FriendEntry& f : data.friends)
            {
                KeyValues* kv = new KeyValues("friend");
                kv->SetString("Name", f.nick.c_str());
                kv->SetString("Status", !f.online ? "Offline" : (f.ip.empty() ? "Online" : "In game"));
                kv->SetString("Server", ShortName(f.server_name).c_str());
                kv->SetString("Map", f.map.c_str());
                std::string players;
                if (!f.ip.empty() && f.max_players > 0)
                    players = std::to_string(f.players) + "/" + std::to_string(f.max_players);
                kv->SetString("Players", players.c_str());
                kv->SetString("id", f.id.c_str());
                kv->SetString("ip", f.online ? f.ip.c_str() : "");
                kv->SetString("online", f.online ? "1" : "0");
                int item = list_->AddItem(kv, 0, false, false);
                if (f.id == selected)
                    selected_item = item;
            }
        }
        else
        {
            const std::vector<RequestEntry>& src = (kind_ == kPending) ? data.outgoing : data.incoming;
            for (const RequestEntry& r : src)
            {
                KeyValues* kv = new KeyValues("request");
                kv->SetString("Name", r.nick.c_str());
                kv->SetString("Id", r.id.c_str());
                kv->SetString("id", r.id.c_str());
                int item = list_->AddItem(kv, 0, false, false);
                if (r.id == selected)
                    selected_item = item;
            }
        }

        if (selected_item >= 0)
            list_->SetSingleSelectedItem(selected_item);
    }

    void RefreshGroup(const FriendsData& data)
    {
        in_group_ = !data.group_id.empty();
        is_owner_ = in_group_ && data.group_owner;

        button1_->SetText(in_group_ ? "Leave Group" : "Create Group");
        button2_->SetVisible(in_group_);
        kick_btn_->SetVisible(is_owner_);
        send_->SetEnabled(in_group_);
        group_input_->SetEnabled(in_group_);
        label1_->SetText(in_group_ ? ("Group ID: " + data.group_id).c_str() : "");

        list_->DeleteAllItems();
        for (const GroupMember& m : data.group_members)
        {
            KeyValues* kv = new KeyValues("member");
            kv->SetString("Name", ((m.owner ? "[Owner] " : "") + m.nick).c_str());
            list_->AddItem(kv, 0, false, false);
        }

        // rebuild the log only when something new arrived (keeps the scroll position otherwise)
        std::string sig = data.group_id + "|" + std::to_string(data.group_msgs.size()) + "|";
        if (!data.group_msgs.empty())
            sig += data.group_msgs.back().nick + data.group_msgs.back().text;
        if (sig == log_sig_)
            return;
        log_sig_ = sig;

        log_->SetText("");
        if (!in_group_)
        {
            log_->InsertColorChange(Color(160, 160, 160, 255));
            log_->InsertString("You are not in a group chat.\nPress Create Group, or ask a friend to add you.\n");
        }
        else
        {
            for (const GroupMsg& m : data.group_msgs)
            {
                if (m.kind == "system")
                {
                    log_->InsertColorChange(Color(255, 170, 60, 255));
                    log_->InsertString(("System: " + m.text + "\n").c_str());
                    continue;
                }
                if (m.prefix.find("[Owner]") != std::string::npos)
                {
                    log_->InsertColorChange(Color(255, 200, 60, 255));
                    log_->InsertString("[Owner] ");
                }
                if (m.prefix.find("[Cyber-Devs]") != std::string::npos)
                {
                    log_->InsertColorChange(Color(255, 80, 80, 255));
                    log_->InsertString("[Cyber-Devs] ");
                }
                log_->InsertColorChange(Color(130, 180, 255, 255));
                log_->InsertString((m.nick + ": ").c_str());
                log_->InsertColorChange(Color(230, 230, 230, 255));
                log_->InsertString((m.text + "\n").c_str());
            }
        }
        log_->GotoTextEnd();
    }

    void OnCommand(const char* command) override
    {
        const std::string cmd = command ? command : "";

        if (cmd == "gmain")
        {
            if (!in_group_)
            {
                dialog_->SendCommand("g_create", "");
                dialog_->SetStatus("Creating group...");
            }
            else
            {
                vgui2::QueryBox* box = new vgui2::QueryBox("Group Chat",
                    is_owner_ ? "You are the owner: the group will be closed for everybody. Leave?" : "Leave this group?", this);
                box->SetOKCommand(new KeyValues("Command", "command", "leave_yes"));
                box->AddActionSignalTarget(this);
                box->DoModal();
            }
        }
        else if (cmd == "leave_yes")
        {
            dialog_->SendCommand("g_leave", "");
            dialog_->SetStatus("Working...");
        }
        else if (cmd == "gsend")
        {
            if (!in_group_)
                return;
            char text[256];
            group_input_->GetText(text, sizeof(text));
            const std::string msg = Trim(text);
            if (msg.empty())
                return;
            dialog_->SendCommand("g_send", msg.c_str());
            group_input_->SetText("");
        }
        else if (cmd == "gadd" || cmd == "gkick")
        {
            CGroupPickDialog* pick = new CGroupPickDialog(dialog_, cmd == "gkick");
            pick->DoModal();
        }
        else if (cmd == "add")
        {
            char text[128];
            entry_->GetText(text, sizeof(text));
            std::string target = Trim(text);
            if (target.empty())
            {
                dialog_->SetStatus("Type a nickname or a 10-digit ID.");
                return;
            }
            dialog_->SendCommand("add", target.c_str());
            entry_->SetText("");
            dialog_->SetStatus("Sending friend request...");
        }
        else if (cmd == "join")
        {
            dialog_->JoinServer(SelectedField("ip"));
        }
        else if (cmd == "invite")
        {
            const std::string id = SelectedId();
            if (id.empty())
                return;
            if (dialog_->Data().my_server_ip.empty())
            {
                dialog_->SetStatus("Join a server first, then you can invite your friends.");
                return;
            }
            dialog_->SendCommand("invite", id.c_str());
            dialog_->SetStatus("Sending invite...");
        }
        else if (cmd == "remove")
        {
            const std::string id = SelectedId();
            if (id.empty())
                return;
            pending_remove_id_ = id;
            vgui2::QueryBox* box = new vgui2::QueryBox("Remove Friend", "Are you sure you want to remove this friend?", this);
            box->SetOKCommand(new KeyValues("Command", "command", "remove_yes"));
            box->SetCancelCommand(new KeyValues("Command", "command", "remove_no"));
            box->AddActionSignalTarget(this);
            box->DoModal();
        }
        else if (cmd == "remove_yes")
        {
            if (pending_remove_id_.empty())
                return;
            dialog_->SendCommand("remove", pending_remove_id_.c_str());
            dialog_->SetStatus("Working...");
            // drop the friend from the list right away; the launcher's next data file confirms it
            if (list_ && list_->GetSelectedItemsCount() > 0)
                list_->RemoveItem(list_->GetSelectedItem(0));
            pending_remove_id_.clear();
        }
        else if (cmd == "remove_no")
        {
            pending_remove_id_.clear();
        }
        else if (cmd == "accept" || cmd == "decline" || cmd == "cancel")
        {
            const std::string id = SelectedId();
            if (id.empty())
                return;
            dialog_->SendCommand(cmd.c_str(), id.c_str());
            dialog_->SetStatus("Working...");
        }
        else
        {
            BaseClass::OnCommand(command);
        }
    }

    void OnThink() override
    {
        BaseClass::OnThink();

        if (kind_ == kAdd || kind_ == kGroup || !list_)
            return;

        const bool has_selection = !SelectedId().empty();

        if (kind_ == kFriends)
        {
            button1_->SetEnabled(!SelectedField("ip").empty());
            button2_->SetEnabled(has_selection);
            // grey unless you are on a server and the selected friend is online
            invite_btn_->SetEnabled(has_selection && SelectedField("online") == "1" && !dialog_->Data().my_server_ip.empty());
        }
        else
        {
            button1_->SetEnabled(has_selection);
            if (button2_)
                button2_->SetEnabled(has_selection);
        }
    }

protected:
    void PerformLayout() override
    {
        BaseClass::PerformLayout();

        int w = 0;
        int h = 0;
        GetSize(w, h);

        if (kind_ == kGroup)
        {
            const int side = 176;
            const int lw = w - 16 - side - 8;
            const int rx = 8 + lw + 8;

            log_->SetBounds(8, 8, lw, h - 8 - 40);
            group_input_->SetBounds(8, h - 32, lw - 74, 24);
            send_->SetBounds(8 + lw - 66, h - 33, 66, 26);

            list_->SetBounds(rx, 8, side, 130);
            button2_->SetBounds(rx, 144, side, 26);
            kick_btn_->SetBounds(rx, 174, side, 26);
            button1_->SetBounds(rx, 204, side, 26);
            label1_->SetBounds(rx, 236, side, 20);
            return;
        }

        if (kind_ == kAdd)
        {
            label1_->SetBounds(12, 12, w - 24, 20);
            id_box_->SetBounds(12, 36, 220, 24);
            label2_->SetBounds(12, 84, w - 24, 20);
            entry_->SetBounds(12, 108, 260, 24);
            button1_->SetBounds(282, 108, 110, 24);
            return;
        }

        list_->SetBounds(8, 8, w - 16, h - 52);
        if (kind_ == kFriends && invite_btn_)
        {
            // Invite to Server | Join Server | Remove
            invite_btn_->SetBounds(8, h - 36, 130, 26);
            button1_->SetBounds(146, h - 36, 120, 26);
            button2_->SetBounds(274, h - 36, 120, 26);
            return;
        }
        button1_->SetBounds(8, h - 36, 120, 26);
        if (button2_)
            button2_->SetBounds(136, h - 36, 120, 26);
    }

private:
    std::string SelectedId() { return SelectedField("id"); }

    std::string SelectedField(const char* key)
    {
        if (!list_ || list_->GetSelectedItemsCount() <= 0)
            return std::string();
        KeyValues* kv = list_->GetItem(list_->GetSelectedItem(0));
        return kv ? std::string(kv->GetString(key, "")) : std::string();
    }

    CFriendsDialog* dialog_;
    Kind kind_;
    vgui2::ListPanel* list_;
    vgui2::Button* button1_;
    vgui2::Button* button2_;
    vgui2::Button* invite_btn_ = nullptr;
    vgui2::TextEntry* entry_;
    vgui2::TextEntry* id_box_;
    vgui2::Label* label1_;
    vgui2::Label* label2_;
    std::string pending_remove_id_;

    // Group Chat tab
    vgui2::RichText* log_ = nullptr;
    CGroupInput* group_input_ = nullptr;
    vgui2::Button* send_ = nullptr;
    vgui2::Button* kick_btn_ = nullptr;
    bool in_group_ = false;
    bool is_owner_ = false;
    std::string log_sig_;
};

//-----------------------------------------------------------------------------
// The window
//-----------------------------------------------------------------------------
CFriendsDialog::CFriendsDialog(vgui2::Panel* parent)
    : BaseClass(parent, "FriendsDialog", true)
{
    SetTitle("Friends", true);
    SetMinimumSize(520, 340);
    SetSize(600, 420);

    page_friends_ = new CFriendsPage(this, CFriendsPage::kFriends);
    page_group_ = new CFriendsPage(this, CFriendsPage::kGroup);
    page_add_ = new CFriendsPage(this, CFriendsPage::kAdd);
    page_invites_ = new CFriendsPage(this, CFriendsPage::kInvites);
    page_pending_ = new CFriendsPage(this, CFriendsPage::kPending);

    sheet_ = new vgui2::PropertySheet(this, "FriendsTabs");
    sheet_->SetTabWidth(124);   // room for "Group Chat (+100)"
    sheet_->AddPage(page_friends_, "Friends List");
    sheet_->AddPage(page_group_, "Group Chat");
    sheet_->AddPage(page_add_, "Add Friend");
    sheet_->AddPage(page_invites_, "Invites");
    sheet_->AddPage(page_pending_, "Pending");

    status_label_ = new vgui2::Label(this, "StatusLabel", "");

    sheet_->SetActivePage(page_friends_);
}

void CFriendsDialog::Activate()
{
    BaseClass::Activate();

    SendCommand("refresh", "");
    next_poll_ = std::chrono::steady_clock::time_point{};
    last_raw_.clear();
    PollData();
}

void CFriendsDialog::OnThink()
{
    BaseClass::OnThink();

    const auto now = std::chrono::steady_clock::now();
    if (now >= next_poll_)
    {
        next_poll_ = now + std::chrono::milliseconds(700);
        PollData();
    }

    // the launcher must know when the Group Chat tab is on screen, so it does not pop up what you already see
    const bool group_open = IsGroupTabActive();
    if (group_open != ui_group_open_ || (group_open && now >= next_ui_write_))
    {
        ui_group_open_ = group_open;
        next_ui_write_ = now + std::chrono::seconds(1);
        WriteUiState(group_open);
    }

    UpdateTabTitles();
}

bool CFriendsDialog::IsGroupTabActive()
{
    return IsVisible() && sheet_ && sheet_->GetActivePage() == static_cast<vgui2::Panel*>(page_group_);
}

void CFriendsDialog::WriteUiState(bool group_open)
{
    std::ofstream f(kUiFile, std::ios::binary | std::ios::trunc);
    if (!f)
        return;
    f << "group_tab=" << (group_open ? 1 : 0) << '\n';
}

void CFriendsDialog::OnClose()
{
    ui_group_open_ = false;
    WriteUiState(false);
    BaseClass::OnClose();
}

// messages that arrived while you were not looking at the Group Chat tab
void CFriendsDialog::UpdateGroupUnread()
{
    if (data_.group_id.empty())
    {
        group_seen_gid_.clear();
        group_seen_seq_ = -1;
        group_unread_ = 0;
        return;
    }

    if (group_seen_gid_ != data_.group_id)
    {
        // new group: its history does not count as unread
        group_seen_gid_ = data_.group_id;
        group_seen_seq_ = data_.group_seq;
    }

    if (IsGroupTabActive() || group_seen_seq_ < 0)
        group_seen_seq_ = data_.group_seq;

    group_unread_ = static_cast<int>(std::max<long long>(0, data_.group_seq - group_seen_seq_));
}

void CFriendsDialog::UpdateTabTitles()
{
    UpdateGroupUnread();

    // tab index = AddPage order: Friends List, Group Chat, Add Friend, Invites, Pending
    const int counts[5] = {
        static_cast<int>(data_.friends.size()),
        group_unread_,
        0,
        static_cast<int>(data_.incoming.size()),
        static_cast<int>(data_.outgoing.size()),
    };
    static const char* const names[5] = {"Friends List", "Group Chat", "Add Friend", "Invites", "Pending"};

    bool changed = false;
    for (int i = 0; i < 5; i++)
    {
        if (counts[i] == tab_counts_[i])
            continue;
        tab_counts_[i] = counts[i];
        changed = true;

        std::string title = names[i];
        if (i != 2 && counts[i] > 0)
            title += " (" + FormatCount(counts[i]) + ")";

        char buf[64];
        std::snprintf(buf, sizeof(buf), "%s", title.c_str());
        sheet_->SetTabTitle(i, buf);
    }

    if (changed)
        sheet_->InvalidateLayout();   // tabs change width with the text
}

void CFriendsDialog::PollData()
{
    std::string raw;
    if (!ReadWholeFile(kDataFile, raw))
    {
        if (last_raw_.empty())
            SetStatus("CyberLauncher is not running. Start the game with the launcher.");
        return;
    }

    if (raw == last_raw_)
        return;

    FriendsData parsed;
    if (!ParseData(raw, parsed))
        return;   // half-written file, try again on the next poll

    last_raw_ = raw;
    data_ = parsed;

    page_friends_->Refresh(data_);
    page_group_->Refresh(data_);
    page_add_->Refresh(data_);
    page_pending_->Refresh(data_);
    page_invites_->Refresh(data_);

    if (data_.status != last_launcher_status_)
    {
        last_launcher_status_ = data_.status;
        if (!data_.status.empty())
            SetStatus(data_.status);
    }
}

void CFriendsDialog::SendCommand(const char* verb, const char* arg)
{
    std::string clean = arg ? arg : "";
    for (char& c : clean)
    {
        if (c == '\t' || c == '\r' || c == '\n')
            c = ' ';
    }

    std::ofstream f(kCmdFile, std::ios::binary | std::ios::app);
    if (!f)
        return;
    f << verb << '\t' << clean << '\n';
}

void CFriendsDialog::JoinServer(const std::string& ip)
{
    if (ip.size() < 7 || ip.size() > 21)
    {
        SetStatus("This friend is not on a server right now.");
        return;
    }

    for (char c : ip)
    {
        if (!(std::isdigit(static_cast<unsigned char>(c)) || c == '.' || c == ':'))
        {
            SetStatus("Bad server address.");
            return;
        }
    }

    engine->pfnClientCmd((std::string("connect ") + ip + "\n").c_str());
    Close();
}

void CFriendsDialog::SetStatus(const std::string& text)
{
    status_label_->SetText(text.c_str());
}

void CFriendsDialog::PerformLayout()
{
    BaseClass::PerformLayout();

    int w = 0;
    int h = 0;
    GetSize(w, h);

    sheet_->SetBounds(8, 30, w - 16, h - 30 - 34);
    status_label_->SetBounds(12, h - 28, w - 24, 20);
}
