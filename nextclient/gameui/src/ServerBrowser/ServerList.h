#pragma once

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>
#include <steam/steam_api.h>
#include "serveritem.h"
#include "IServerRefreshResponse.h"
#include "IGameList.h"
#include "ExtraServers.h"

class CServerList : public ISteamMatchmakingServerListResponse
{
    IServerRefreshResponse* response_target_;
    HServerListRequest server_list_request_ = nullptr;

    // key - server id
    std::unordered_map<int, serveritem_t> servers_;
    uint32_t revision_{};

    // Extra servers (ExtraServers.h) are pinged directly after the master list refresh completes,
    // so a server that is already in the master list is never listed twice
    class ExtraServerPing;
    static constexpr int kExtraServerIdBase = 0x40000000;

    std::vector<ExtraServerAddress> extra_addresses_;
    std::vector<std::unique_ptr<ExtraServerPing>> extra_pings_;
    bool extra_servers_enabled_ = false;
    bool extra_pings_allowed_ = false;

public:
    explicit CServerList(IServerRefreshResponse* response_target);
    ~CServerList();

    void SetRequest(HServerListRequest hRequest);
    void RequestFavorites(MatchMakingKeyValuePair_t **ppchFilters, uint32 nFilters);
    void RequestInternet(MatchMakingKeyValuePair_t **ppchFilters, uint32 nFilters);
    void RequestUnique(MatchMakingKeyValuePair_t **ppchFilters, uint32 nFilters);
    void RequestHistory(MatchMakingKeyValuePair_t **ppchFilters, uint32 nFilters);
    void RequestFriends(MatchMakingKeyValuePair_t **ppchFilters, uint32 nFilters);
    void RequestLan();

    // Only the Internet tab lists the extra servers. Takes effect with the next RequestInternet
    void SetExtraServersEnabled(bool enabled);

    bool IsServerExists(int iServer);
    serveritem_t &GetServer(int iServer);
    unsigned int ServerCount();
    // Changes on every answer, failed answer and clear of the servers
    [[nodiscard]] uint32_t get_revision() const;
    void StartRefreshServer(int iServer);
    void StartRefresh();
    void StopRefresh(IGameList::CancelQueryReason reason);
    void Clear();
    bool IsRefreshing();

    std::unordered_map<int, serveritem_t>::iterator begin();
    std::unordered_map<int, serveritem_t>::iterator end();

    void ServerResponded(HServerListRequest hRequest, int iServer) override;
    void ServerFailedToRespond(HServerListRequest hRequest, int iServer) override;
    void RefreshComplete(HServerListRequest hRequest, EMatchMakingServerResponse response) override;

private:
    void UpdateServerItem(bool successful_response, int iServer);

    static bool IsExtraServerId(int server_id);
    void LoadExtraServers();
    void StartExtraServers();
    void PingExtraServer(size_t index);
    void CancelExtraServers();
    bool IsListedByMaster(const ExtraServerAddress& address) const;
    void OnExtraServerResponded(size_t index, gameserveritem_t& details);
    void OnExtraServerFailed(size_t index);
};

