#include <algorithm>
#include <cctype>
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
                data.friends.push_back(f);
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
        kInvites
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
                kv->SetString("Server", f.ip.c_str());
                kv->SetString("Map", f.map.c_str());
                std::string players;
                if (!f.ip.empty() && f.max_players > 0)
                    players = std::to_string(f.players) + "/" + std::to_string(f.max_players);
                kv->SetString("Players", players.c_str());
                kv->SetString("id", f.id.c_str());
                kv->SetString("ip", f.online ? f.ip.c_str() : "");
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

    void OnCommand(const char* command) override
    {
        const std::string cmd = command ? command : "";

        if (cmd == "add")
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
        else if (cmd == "remove" || cmd == "accept" || cmd == "decline" || cmd == "cancel")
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

        if (kind_ == kAdd || !list_)
            return;

        const bool has_selection = !SelectedId().empty();

        if (kind_ == kFriends)
        {
            button1_->SetEnabled(!SelectedField("ip").empty());
            button2_->SetEnabled(has_selection);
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
    vgui2::TextEntry* entry_;
    vgui2::TextEntry* id_box_;
    vgui2::Label* label1_;
    vgui2::Label* label2_;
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
    page_add_ = new CFriendsPage(this, CFriendsPage::kAdd);
    page_pending_ = new CFriendsPage(this, CFriendsPage::kPending);
    page_invites_ = new CFriendsPage(this, CFriendsPage::kInvites);

    sheet_ = new vgui2::PropertySheet(this, "FriendsTabs");
    sheet_->SetTabWidth(100);
    sheet_->AddPage(page_friends_, "Friends");
    sheet_->AddPage(page_add_, "Add Friend");
    sheet_->AddPage(page_pending_, "Pending");
    sheet_->AddPage(page_invites_, "Invites");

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
