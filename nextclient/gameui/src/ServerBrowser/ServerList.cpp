#include "ServerList.h"

#include <GameUi.h>
#include <next_engine_mini/MatchmakingServersInterface.h>

#include <string>

#include "FileSystem.h"

namespace
{
    constexpr const char* kExtraServersFile = "extra_servers.txt";
    constexpr size_t kMaxExtraServersFileSize = 64 * 1024;

    std::string ReadExtraServersFile()
    {
        std::string text;

        if (g_pFullFileSystem == nullptr)
            return text;

        FileHandle_t file = g_pFullFileSystem->Open(kExtraServersFile, "rb", "GAME");

        if (file == nullptr)
            return text;

        const unsigned size = g_pFullFileSystem->Size(file);

        if (size > 0 && size <= kMaxExtraServersFileSize)
        {
            text.resize(size);
            const int read = g_pFullFileSystem->Read(text.data(), static_cast<int>(size), file);
            text.resize(read > 0 ? static_cast<size_t>(read) : 0);
        }

        g_pFullFileSystem->Close(file);
        return text;
    }
}

class CServerList::ExtraServerPing final : public ISteamMatchmakingPingResponse
{
public:
    ExtraServerPing(CServerList& owner, size_t index) : owner_(owner), index_(index) {}

    void ServerResponded(gameserveritem_t& server) override
    {
        query_ = HSERVERQUERY_INVALID;
        owner_.OnExtraServerResponded(index_, server);
    }

    void ServerFailedToRespond() override
    {
        query_ = HSERVERQUERY_INVALID;
        owner_.OnExtraServerFailed(index_);
    }

    CServerList& owner_;
    size_t index_;
    HServerQuery query_ = HSERVERQUERY_INVALID;
};

CServerList::CServerList(IServerRefreshResponse *response_target) :
    response_target_(response_target)
{

}

CServerList::~CServerList()
{
    Clear();
}

void CServerList::RequestFavorites(MatchMakingKeyValuePair_t **ppchFilters, uint32 nFilters)
{
    Clear();

    server_list_request_ = EngineMini()->GetSteamMatchmakingServers()->RequestFavoritesServerList(SteamUtils()->GetAppID(), ppchFilters, nFilters, this);
}

void CServerList::RequestInternet(MatchMakingKeyValuePair_t **ppchFilters, uint32 nFilters)
{
    Clear();

    LoadExtraServers();
    extra_pings_allowed_ = extra_servers_enabled_;

    server_list_request_ = EngineMini()->GetSteamMatchmakingServers()->RequestInternetServerList(SteamUtils()->GetAppID(), ppchFilters, nFilters, this);
}

void CServerList::SetExtraServersEnabled(bool enabled)
{
    extra_servers_enabled_ = enabled;
}

void CServerList::RequestUnique(MatchMakingKeyValuePair_t **ppchFilters, uint32 nFilters)
{
    Clear();
}

void CServerList::RequestHistory(MatchMakingKeyValuePair_t **ppchFilters, uint32 nFilters)
{
    Clear();

    server_list_request_ = EngineMini()->GetSteamMatchmakingServers()->RequestHistoryServerList(SteamUtils()->GetAppID(), ppchFilters, nFilters, this);
}

void CServerList::RequestFriends(MatchMakingKeyValuePair_t **ppchFilters, uint32 nFilters)
{
    Clear();

    server_list_request_ = EngineMini()->GetSteamMatchmakingServers()->RequestFriendsServerList(SteamUtils()->GetAppID(), ppchFilters, nFilters, this);
}

void CServerList::RequestLan()
{
    Clear();

    server_list_request_ = EngineMini()->GetSteamMatchmakingServers()->RequestLANServerList(SteamUtils()->GetAppID(), this);
}

bool CServerList::IsServerExists(int iServer)
{
    return servers_.count(iServer) > 0;
}

serveritem_t &CServerList::GetServer(int iServer)
{
    return servers_.at(iServer);
}

unsigned int CServerList::ServerCount()
{
    if (server_list_request_ == nullptr)
        return 0;

    return EngineMini()->GetSteamMatchmakingServers()->GetServerCount(server_list_request_);
}

uint32_t CServerList::get_revision() const
{
    return revision_;
}

void CServerList::StartRefreshServer(int iServer)
{
    if (servers_.count(iServer) == 0)
        return;

    if (IsExtraServerId(iServer))
    {
        PingExtraServer(static_cast<size_t>(iServer - kExtraServerIdBase));
        return;
    }

    if (server_list_request_ == nullptr)
        return;

    EngineMini()->GetSteamMatchmakingServers()->RefreshServer(server_list_request_, iServer);
}

void CServerList::StartRefresh()
{
    if (server_list_request_ == nullptr)
        return;

    extra_pings_allowed_ = extra_servers_enabled_;

    EngineMini()->GetSteamMatchmakingServers()->RefreshQuery(server_list_request_);
}

void CServerList::StopRefresh(IGameList::CancelQueryReason reason)
{
    extra_pings_allowed_ = false;
    CancelExtraServers();

    if (server_list_request_ == nullptr)
        return;

    EngineMini()->GetSteamMatchmakingServers()->CancelQuery(server_list_request_);
}

void CServerList::Clear()
{
    extra_pings_allowed_ = false;
    CancelExtraServers();
    extra_pings_.clear();
    extra_addresses_.clear();

    if (server_list_request_ == nullptr)
        return;

    if (IsRefreshing())
        EngineMini()->GetSteamMatchmakingServers()->CancelQuery(server_list_request_);

    EngineMini()->GetSteamMatchmakingServers()->ReleaseRequest(server_list_request_);

    server_list_request_ = nullptr;
    servers_.clear();
    revision_++;
}

bool CServerList::IsRefreshing()
{
    if (server_list_request_ == nullptr)
        return false;

    return EngineMini()->GetSteamMatchmakingServers()->IsRefreshing(server_list_request_);
}

std::unordered_map<int, serveritem_t>::iterator CServerList::begin()
{
    return servers_.begin();
}

std::unordered_map<int, serveritem_t>::iterator CServerList::end()
{
    return servers_.end();
}

void CServerList::ServerResponded(HServerListRequest hRequest, int iServer)
{
    if (server_list_request_ != hRequest)
        return;

    UpdateServerItem(true, iServer);

    response_target_->ServerResponded(servers_.at(iServer));
}

void CServerList::ServerFailedToRespond(HServerListRequest hRequest, int iServer)
{
    if (server_list_request_ != hRequest)
        return;

    UpdateServerItem(false, iServer);

    response_target_->ServerFailedToRespond(servers_.at(iServer));
}

void CServerList::RefreshComplete(HServerListRequest hRequest, EMatchMakingServerResponse response)
{
    if (server_list_request_ != hRequest)
        return;

    response_target_->RefreshComplete();

    // After the master list is final, so a server found by both is listed once
    if (extra_pings_allowed_)
        StartExtraServers();
}

void CServerList::UpdateServerItem(bool successful_response, int iServer)
{
    auto server_details = EngineMini()->GetSteamMatchmakingServers()->GetServerDetails(server_list_request_, iServer);

    ServerDetailsNext next_details{};
    EngineMini()->GetSteamMatchmakingServers()->GetServerDetailsNext(server_list_request_, iServer, &next_details);

    if (servers_.contains(iServer))
    {
        servers_.at(iServer).gs = *server_details;
        servers_.at(iServer).next_details = next_details;
        servers_.at(iServer).hadSuccessfulResponse = successful_response;
    }
    else
    {
        servers_.emplace(iServer, serveritem_t(successful_response, iServer, *server_details, next_details));
    }

    revision_++;
}

bool CServerList::IsExtraServerId(int server_id)
{
    return server_id >= kExtraServerIdBase;
}

void CServerList::LoadExtraServers()
{
    extra_addresses_.clear();

    if (extra_servers_enabled_)
        extra_addresses_ = MergeExtraServers(ReadExtraServersFile());

    extra_pings_.clear();

    for (size_t i = 0; i < extra_addresses_.size(); i++)
        extra_pings_.push_back(std::make_unique<ExtraServerPing>(*this, i));
}

void CServerList::StartExtraServers()
{
    for (size_t i = 0; i < extra_pings_.size(); i++)
        PingExtraServer(i);
}

void CServerList::PingExtraServer(size_t index)
{
    if (index >= extra_pings_.size())
        return;

    ExtraServerPing& ping = *extra_pings_[index];

    // One ping at a time per address
    if (ping.query_ != HSERVERQUERY_INVALID)
        return;

    const ExtraServerAddress& address = extra_addresses_[index];

    ping.query_ = EngineMini()->GetSteamMatchmakingServers()->PingServer(address.ip, address.port, &ping);
}

void CServerList::CancelExtraServers()
{
    for (auto& ping : extra_pings_)
    {
        if (ping->query_ == HSERVERQUERY_INVALID)
            continue;

        EngineMini()->GetSteamMatchmakingServers()->CancelServerQuery(ping->query_);
        ping->query_ = HSERVERQUERY_INVALID;
    }
}

bool CServerList::IsListedByMaster(const ExtraServerAddress& address) const
{
    for (const auto& [id, server] : servers_)
    {
        if (IsExtraServerId(id))
            continue;

        const auto& net = server.gs.m_NetAdr;

        if (net.GetIP() == address.ip && (net.GetQueryPort() == address.port || net.GetConnectionPort() == address.port))
            return true;
    }

    return false;
}

void CServerList::OnExtraServerResponded(size_t index, gameserveritem_t& details)
{
    if (!extra_servers_enabled_ || index >= extra_addresses_.size())
        return;

    const int id = kExtraServerIdBase + static_cast<int>(index);
    const bool known = servers_.contains(id);

    if (!known && IsListedByMaster(extra_addresses_[index]))
        return;

    if (known)
    {
        servers_.at(id).gs = details;
        servers_.at(id).hadSuccessfulResponse = true;
    }
    else
    {
        servers_.emplace(id, serveritem_t(true, id, details, ServerDetailsNext{}));
    }

    revision_++;

    response_target_->ServerResponded(servers_.at(id));
}

void CServerList::OnExtraServerFailed(size_t index)
{
    if (index >= extra_addresses_.size())
        return;

    const int id = kExtraServerIdBase + static_cast<int>(index);

    // A server that never answered is not listed at all
    if (!servers_.contains(id))
        return;

    servers_.at(id).hadSuccessfulResponse = false;
    revision_++;

    response_target_->ServerFailedToRespond(servers_.at(id));
}
