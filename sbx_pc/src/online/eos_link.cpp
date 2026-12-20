// The EOS back-end: internet play through Epic Online Services. Login is
// EOS Connect with a device ID (no Epic account); a hosted session is a public
// lobby the joiner never joins (it only needs the owner's user ID); packets go
// over EOS P2P, datagrams on channel 0, streams on channel 1. Each user gets a
// made-up 10.x.y.z address hashed from its user ID, the same on every PC.
// Credentials: eos/config.ini, a player client only, never a trusted-server
// one. Stats go to EOS Stats and are read from EOS Leaderboards (the
// StatsService; online/stats.cpp). Built only with SBX_HAS_EOS. See
// docs/online.md.

#include "online/link.h"
#include "online/online.h"

#include <memory>

#if SBX_HAS_EOS

#include "base/log.h"
#include "base/settings_file.h"
#include "online/host_net.h"

#include <eos_connect.h>
#include <eos_leaderboards.h>
#include <eos_lobby.h>
#include <eos_logging.h>
#include <eos_p2p.h>
#include <eos_sdk.h>
#include <eos_stats.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <cstring>
#include <deque>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <thread>

namespace sbx::online {

namespace {

using Clock = std::chrono::steady_clock;

constexpr int kProtocol = 2;  // bump when the packet header or attributes change (2: addon cars' key message)
constexpr const char* kBucket = "sbx-pc:1";
constexpr const char* kSocketName = "SBX";
constexpr uint8_t kDatagramChannel = 0;
constexpr uint8_t kStreamChannel = 1;
constexpr size_t kHeaderSize = 5;
constexpr auto kLoginWait = std::chrono::seconds(15);
constexpr auto kSearchWait = std::chrono::seconds(5);
constexpr size_t kMaxInbox = 1024;

struct Config {
  std::string product_id, sandbox_id, deployment_id, client_id, client_secret;
  bool Complete() const {
    return !product_id.empty() && !sandbox_id.empty() && !deployment_id.empty() &&
           !client_id.empty() && !client_secret.empty();
  }
};

std::string Trim(std::string s) {
  s.erase(0, s.find_first_not_of(" \t\r\n"));
  s.erase(s.find_last_not_of(" \t\r\n") + 1);
  return s;
}

std::filesystem::path ConfigPath() {
  return settings_file::Path().parent_path() / "eos" / "config.ini";
}

std::optional<Config> ReadConfig() {
  std::ifstream file(ConfigPath());
  if (!file) return std::nullopt;
  Config config;
  std::string line;
  while (std::getline(file, line)) {
    line = Trim(line);
    if (line.empty() || line[0] == ';' || line[0] == '#' || line[0] == '[') continue;
    const size_t equals = line.find('=');
    if (equals == std::string::npos) continue;
    const std::string key = Trim(line.substr(0, equals));
    const std::string value = Trim(line.substr(equals + 1));
    if (key == "product_id") config.product_id = value;
    if (key == "sandbox_id") config.sandbox_id = value;
    if (key == "deployment_id") config.deployment_id = value;
    if (key == "client_id") config.client_id = value;
    if (key == "client_secret") config.client_secret = value;
  }
  return config;
}

std::string UserIdString(EOS_ProductUserId id) {
  char text[EOS_PRODUCTUSERID_MAX_LENGTH + 1] = {};
  int32_t size = sizeof(text);
  if (!id || EOS_ProductUserId_ToString(id, text, &size) != EOS_EResult::EOS_Success) return "";
  return text;
}

std::string Hex(const uint8_t* bytes, size_t size) {
  static const char* digits = "0123456789abcdef";
  std::string text;
  for (size_t i = 0; i < size; ++i) {
    text += digits[bytes[i] >> 4];
    text += digits[bytes[i] & 15];
  }
  return text;
}

bool FromHex(const std::string& text, uint8_t* bytes, size_t size) {
  if (text.size() != size * 2) return false;
  for (size_t i = 0; i < size; ++i) {
    unsigned value = 0;
    if (std::sscanf(text.c_str() + i * 2, "%2x", &value) != 1) return false;
    bytes[i] = uint8_t(value);
  }
  return true;
}

void OnEosLog(const EOS_LogMessage* message) {
  if (int(message->Level) <= int(EOS_ELogLevel::EOS_LOG_Warning)) {
    SBX_LOG_WARN("EOS [{}] {}", message->Category, message->Message);
  } else {
    Log("EOS [{}] {}", message->Category, message->Message);
  }
}

class EosLink final : public Link, public StatsService {
 public:
  explicit EosLink(const Config& config) : config_(config) {
    socket_id_.ApiVersion = EOS_P2P_SOCKETID_API_LATEST;
    std::snprintf(socket_id_.SocketName, sizeof(socket_id_.SocketName), "%s", kSocketName);
  }

  ~EosLink() override {
    if (platform_) EOS_Platform_Release(platform_);
  }

  // Starts the SDK and logs in, waiting up to kLoginWait.
  bool Start() {
    EOS_InitializeOptions init{};
    init.ApiVersion = EOS_INITIALIZE_API_LATEST;
    init.ProductName = "SBX PC";
    init.ProductVersion = "1";
    const EOS_EResult initialized = EOS_Initialize(&init);
    if (initialized != EOS_EResult::EOS_Success &&
        initialized != EOS_EResult::EOS_AlreadyConfigured) {
      SBX_LOG_WARN("online: EOS_Initialize failed: {}", EOS_EResult_ToString(initialized));
      return false;
    }
    EOS_Logging_SetCallback(OnEosLog);
    EOS_Logging_SetLogLevel(EOS_ELogCategory::EOS_LC_ALL_CATEGORIES,
                            LogEnabled() ? EOS_ELogLevel::EOS_LOG_Info
                                         : EOS_ELogLevel::EOS_LOG_Warning);

    EOS_Platform_Options options{};
    options.ApiVersion = EOS_PLATFORM_OPTIONS_API_LATEST;
    options.ProductId = config_.product_id.c_str();
    options.SandboxId = config_.sandbox_id.c_str();
    options.DeploymentId = config_.deployment_id.c_str();
    options.ClientCredentials.ClientId = config_.client_id.c_str();
    options.ClientCredentials.ClientSecret = config_.client_secret.c_str();
    options.bIsServer = EOS_FALSE;
    options.Flags = EOS_PF_DISABLE_OVERLAY;
    platform_ = EOS_Platform_Create(&options);
    if (!platform_) {
      SBX_LOG_WARN("online: EOS_Platform_Create failed (check eos/config.ini)");
      return false;
    }
    connect_ = EOS_Platform_GetConnectInterface(platform_);
    lobby_ = EOS_Platform_GetLobbyInterface(platform_);
    p2p_ = EOS_Platform_GetP2PInterface(platform_);
    stats_ = EOS_Platform_GetStatsInterface(platform_);
    leaderboards_ = EOS_Platform_GetLeaderboardsInterface(platform_);

    EOS_Connect_AddNotifyAuthExpirationOptions expiry{};
    expiry.ApiVersion = EOS_CONNECT_ADDNOTIFYAUTHEXPIRATION_API_LATEST;
    EOS_Connect_AddNotifyAuthExpiration(connect_, &expiry, this,
                                        [](const EOS_Connect_AuthExpirationCallbackInfo* info) {
                                          static_cast<EosLink*>(info->ClientData)->Login();
                                        });

    CreateDeviceId();
    const auto until = Clock::now() + kLoginWait;
    while (!local_user_ && !login_failed_ && Clock::now() < until) {
      EOS_Platform_Tick(platform_);
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (!local_user_) {
      SBX_LOG_WARN("online: EOS login {}", login_failed_ ? "failed" : "timed out");
      return false;  // online.cpp falls back to the LAN back-end
    }
    return true;
  }

  const char* Name() const override { return "eos"; }

  Address LocalAddress() const override { return local_address_; }

  void Pump() override {
    EOS_Platform_Tick(platform_);
    ReceivePackets();
  }

  void Send(Address to, const Packet& packet) override {
    if (!local_user_) return;
    const auto it = users_by_address_.find(to);
    if (it == users_by_address_.end()) {
      Log("EOS: no user for {}", host::ToString(to));
      return;
    }
    std::vector<uint8_t> bytes(kHeaderSize + packet.data.size());
    bytes[0] = uint8_t(packet.kind);
    bytes[1] = uint8_t(packet.from_port >> 8);
    bytes[2] = uint8_t(packet.from_port);
    bytes[3] = uint8_t(packet.to_port >> 8);
    bytes[4] = uint8_t(packet.to_port);
    std::memcpy(bytes.data() + kHeaderSize, packet.data.data(), packet.data.size());
    if (bytes.size() > EOS_P2P_MAX_PACKET_SIZE) {
      // Only the game's voice packets (type 10) can be this big.
      if (!warned_size_) Log("EOS: dropped a {}-byte packet (over P2P's limit)", bytes.size());
      warned_size_ = true;
      return;
    }
    const bool datagram = packet.kind == PacketKind::kDatagram;
    EOS_P2P_SendPacketOptions send{};
    send.ApiVersion = EOS_P2P_SENDPACKET_API_LATEST;
    send.LocalUserId = local_user_;
    send.RemoteUserId = it->second;
    send.SocketId = &socket_id_;
    send.Channel = datagram ? kDatagramChannel : kStreamChannel;
    send.DataLengthBytes = uint32_t(bytes.size());
    send.Data = bytes.data();
    send.bAllowDelayedDelivery = EOS_TRUE;  // queued while the connection opens
    send.Reliability = datagram ? EOS_EPacketReliability::EOS_PR_UnreliableUnordered
                                : EOS_EPacketReliability::EOS_PR_ReliableOrdered;
    send.bDisableAutoAcceptConnection = EOS_FALSE;
    const EOS_EResult result = EOS_P2P_SendPacket(p2p_, &send);
    if (result != EOS_EResult::EOS_Success) {
      Log("EOS: send to {} failed: {}", host::ToString(to), EOS_EResult_ToString(result));
    }
  }

  bool Receive(Packet& packet) override {
    if (inbox_.empty()) return false;
    packet = std::move(inbox_.front());
    inbox_.pop_front();
    return true;
  }

  void Advertise(const SessionAd* ad) override {
    if (!local_user_) return;
    if (!ad) {
      ad_.reset();
      if (!lobby_id_.empty()) DestroyLobby();
      return;
    }
    ad_ = *ad;
    if (!lobby_id_.empty()) {
      UpdateLobby();
    } else if (!creating_lobby_) {
      CreateLobby();
    }
  }

  std::vector<SessionAd> Search() override {
    std::vector<SessionAd> found;
    if (!local_user_) return found;

    EOS_HLobbySearch search = nullptr;
    EOS_Lobby_CreateLobbySearchOptions create{};
    create.ApiVersion = EOS_LOBBY_CREATELOBBYSEARCH_API_LATEST;
    create.MaxResults = 20;
    if (EOS_Lobby_CreateLobbySearch(lobby_, &create, &search) != EOS_EResult::EOS_Success) {
      return found;
    }

    EOS_Lobby_AttributeData bucket{};
    bucket.ApiVersion = EOS_LOBBY_ATTRIBUTEDATA_API_LATEST;
    bucket.Key = EOS_LOBBY_SEARCH_BUCKET_ID;
    bucket.Value.AsUtf8 = kBucket;
    bucket.ValueType = EOS_ELobbyAttributeType::EOS_AT_STRING;
    EOS_LobbySearch_SetParameterOptions parameter{};
    parameter.ApiVersion = EOS_LOBBYSEARCH_SETPARAMETER_API_LATEST;
    parameter.Parameter = &bucket;
    parameter.ComparisonOp = EOS_EComparisonOp::EOS_CO_EQUAL;
    EOS_LobbySearch_SetParameter(search, &parameter);

    struct Wait {
      bool done = false;
      EOS_EResult result = EOS_EResult::EOS_Success;
    } wait;
    EOS_LobbySearch_FindOptions find{};
    find.ApiVersion = EOS_LOBBYSEARCH_FIND_API_LATEST;
    find.LocalUserId = local_user_;
    EOS_LobbySearch_Find(search, &find, &wait, [](const EOS_LobbySearch_FindCallbackInfo* info) {
      auto* w = static_cast<Wait*>(info->ClientData);
      w->done = true;
      w->result = info->ResultCode;
    });
    const auto until = Clock::now() + kSearchWait;
    while (!wait.done && Clock::now() < until) {
      Pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    if (wait.done && wait.result == EOS_EResult::EOS_Success) {
      EOS_LobbySearch_GetSearchResultCountOptions count_options{};
      count_options.ApiVersion = EOS_LOBBYSEARCH_GETSEARCHRESULTCOUNT_API_LATEST;
      const uint32_t count = EOS_LobbySearch_GetSearchResultCount(search, &count_options);
      for (uint32_t i = 0; i < count; ++i) {
        EOS_LobbySearch_CopySearchResultByIndexOptions copy{};
        copy.ApiVersion = EOS_LOBBYSEARCH_COPYSEARCHRESULTBYINDEX_API_LATEST;
        copy.LobbyIndex = i;
        EOS_HLobbyDetails details = nullptr;
        if (EOS_LobbySearch_CopySearchResultByIndex(search, &copy, &details) !=
            EOS_EResult::EOS_Success) {
          continue;
        }
        if (auto ad = ReadLobby(details)) found.push_back(std::move(*ad));
        EOS_LobbyDetails_Release(details);
      }
    } else {
      Log("EOS: lobby search {}", wait.done ? EOS_EResult_ToString(wait.result) : "timed out");
    }
    EOS_LobbySearch_Release(search);
    Log("EOS: search found {} session(s)", found.size());
    return found;
  }

  StatsService* Stats() override { return this; }

  // --- StatsService ---

  std::string LocalUser() const override { return UserIdString(local_user_); }

  void Ingest(const std::vector<stats::Ingest>& ingests) override {
    if (!local_user_ || ingests.empty()) return;
    std::vector<EOS_Stats_IngestData> data(ingests.size());
    for (size_t i = 0; i < ingests.size(); ++i) {
      data[i].ApiVersion = EOS_STATS_INGESTDATA_API_LATEST;
      data[i].StatName = ingests[i].stat.c_str();
      data[i].IngestAmount = ingests[i].amount;
    }
    EOS_Stats_IngestStatOptions options{};
    options.ApiVersion = EOS_STATS_INGESTSTAT_API_LATEST;
    options.LocalUserId = local_user_;
    options.TargetUserId = local_user_;
    options.Stats = data.data();
    options.StatsCount = uint32_t(data.size());
    EOS_Stats_IngestStat(stats_, &options, nullptr,
                         [](const EOS_Stats_IngestStatCompleteCallbackInfo* info) {
                           SBX_LOG_DEBUG("online: EOS stats ingested: {}",
                                         EOS_EResult_ToString(info->ResultCode));
                         });
  }

  void QueryRanks(const std::string& leaderboard, RanksDone done) override {
    if (!local_user_) {
      done(false, {});
      return;
    }
    struct Job {
      EosLink* self;
      std::string leaderboard;
      RanksDone done;
    };
    auto* job = new Job{this, leaderboard, std::move(done)};
    Queue([job] {
      EOS_Leaderboards_QueryLeaderboardRanksOptions options{};
      options.ApiVersion = EOS_LEADERBOARDS_QUERYLEADERBOARDRANKS_API_LATEST;
      options.LeaderboardId = job->leaderboard.c_str();
      options.LocalUserId = job->self->local_user_;
      EOS_Leaderboards_QueryLeaderboardRanks(
          job->self->leaderboards_, &options, job,
          [](const EOS_Leaderboards_OnQueryLeaderboardRanksCompleteCallbackInfo* info) {
            std::unique_ptr<Job> job(static_cast<Job*>(info->ClientData));
            EosLink* self = job->self;
            const bool ok = info->ResultCode == EOS_EResult::EOS_Success;
            std::vector<stats::Entry> entries;
            if (ok) {
              EOS_Leaderboards_GetLeaderboardRecordCountOptions count_options{};
              count_options.ApiVersion = EOS_LEADERBOARDS_GETLEADERBOARDRECORDCOUNT_API_LATEST;
              const uint32_t count =
                  EOS_Leaderboards_GetLeaderboardRecordCount(self->leaderboards_, &count_options);
              for (uint32_t i = 0; i < count; ++i) {
                EOS_Leaderboards_CopyLeaderboardRecordByIndexOptions copy{};
                copy.ApiVersion = EOS_LEADERBOARDS_COPYLEADERBOARDRECORDBYINDEX_API_LATEST;
                copy.LeaderboardRecordIndex = i;
                EOS_Leaderboards_LeaderboardRecord* record = nullptr;
                if (EOS_Leaderboards_CopyLeaderboardRecordByIndex(self->leaderboards_, &copy,
                                                                  &record) !=
                        EOS_EResult::EOS_Success ||
                    !record) {
                  continue;
                }
                entries.push_back({UserIdString(record->UserId), record->Rank, record->Score,
                                   record->UserDisplayName ? record->UserDisplayName : ""});
                EOS_Leaderboards_LeaderboardRecord_Release(record);
              }
            }
            SBX_LOG_DEBUG("online: EOS leaderboard {}: {}, {} record(s)", job->leaderboard,
                          EOS_EResult_ToString(info->ResultCode), entries.size());
            job->done(ok, std::move(entries));
            self->NextQuery();
          });
    });
  }

  void QueryScores(const std::vector<std::string>& users, const std::vector<StatQuery>& stats,
                   ScoresDone done) override {
    if (!local_user_ || users.empty() || stats.empty()) {
      done(local_user_ != nullptr, {});
      return;
    }
    struct Job {
      EosLink* self;
      std::vector<std::string> users;
      std::vector<StatQuery> stats;
      ScoresDone done;
    };
    auto* job = new Job{this, users, stats, std::move(done)};
    Queue([job] {
      std::vector<EOS_ProductUserId> ids;
      for (const std::string& user : job->users) {
        if (EOS_ProductUserId id = EOS_ProductUserId_FromString(user.c_str())) ids.push_back(id);
      }
      std::vector<EOS_Leaderboards_UserScoresQueryStatInfo> infos(job->stats.size());
      for (size_t i = 0; i < job->stats.size(); ++i) {
        infos[i].ApiVersion = EOS_LEADERBOARDS_USERSCORESQUERYSTATINFO_API_LATEST;
        infos[i].StatName = job->stats[i].name.c_str();
        infos[i].Aggregation = ToEos(job->stats[i].aggregation);
      }
      EOS_Leaderboards_QueryLeaderboardUserScoresOptions options{};
      options.ApiVersion = EOS_LEADERBOARDS_QUERYLEADERBOARDUSERSCORES_API_LATEST;
      options.UserIds = ids.data();
      options.UserIdsCount = uint32_t(ids.size());
      options.StatInfo = infos.data();
      options.StatInfoCount = uint32_t(infos.size());
      options.StartTime = EOS_LEADERBOARDS_TIME_UNDEFINED;
      options.EndTime = EOS_LEADERBOARDS_TIME_UNDEFINED;
      options.LocalUserId = job->self->local_user_;
      EOS_Leaderboards_QueryLeaderboardUserScores(
          job->self->leaderboards_, &options, job,
          [](const EOS_Leaderboards_OnQueryLeaderboardUserScoresCompleteCallbackInfo* info) {
            std::unique_ptr<Job> job(static_cast<Job*>(info->ClientData));
            EosLink* self = job->self;
            const bool ok = info->ResultCode == EOS_EResult::EOS_Success;
            stats::Scores scores;
            for (const StatQuery& stat : job->stats) {
              if (!ok) break;
              for (const std::string& user : job->users) {
                EOS_Leaderboards_CopyLeaderboardUserScoreByUserIdOptions copy{};
                copy.ApiVersion = EOS_LEADERBOARDS_COPYLEADERBOARDUSERSCOREBYUSERID_API_LATEST;
                copy.UserId = EOS_ProductUserId_FromString(user.c_str());
                copy.StatName = stat.name.c_str();
                EOS_Leaderboards_LeaderboardUserScore* score = nullptr;
                if (copy.UserId &&
                    EOS_Leaderboards_CopyLeaderboardUserScoreByUserId(self->leaderboards_, &copy,
                                                                      &score) ==
                        EOS_EResult::EOS_Success &&
                    score) {
                  scores[user][stat.name] = score->Score;
                  EOS_Leaderboards_LeaderboardUserScore_Release(score);
                }
              }
            }
            SBX_LOG_DEBUG("online: EOS user scores ({} user(s), {} stat(s)): {}",
                          job->users.size(), job->stats.size(),
                          EOS_EResult_ToString(info->ResultCode));
            job->done(ok, std::move(scores));
            self->NextQuery();
          });
    });
  }

 private:
  static EOS_ELeaderboardAggregation ToEos(stats::Aggregation aggregation) {
    switch (aggregation) {
      case stats::Aggregation::kMin: return EOS_ELeaderboardAggregation::EOS_LA_Min;
      case stats::Aggregation::kMax: return EOS_ELeaderboardAggregation::EOS_LA_Max;
      case stats::Aggregation::kSum: return EOS_ELeaderboardAggregation::EOS_LA_Sum;
      case stats::Aggregation::kLatest: return EOS_ELeaderboardAggregation::EOS_LA_Latest;
    }
    return EOS_ELeaderboardAggregation::EOS_LA_Sum;
  }

  // The SDK caches one query's records at a time, so queries run one after
  // another: each callback starts the next.
  void Queue(std::function<void()> start) {
    queries_.push_back(std::move(start));
    if (!querying_) NextQuery();
  }
  void NextQuery() {
    querying_ = !queries_.empty();
    if (!querying_) return;
    std::function<void()> start = std::move(queries_.front());
    queries_.pop_front();
    start();
  }

  // FNV-1a of the user ID; remembered both ways.
  Address AddressFor(EOS_ProductUserId user) {
    const std::string id = UserIdString(user);
    uint32_t hash = 2166136261u;
    for (const char c : id) hash = (hash ^ uint8_t(c)) * 16777619u;
    uint32_t low = hash & 0xFFFFFF;
    if ((low & 0xFF) == 0 || (low & 0xFF) == 0xFF) low ^= 0x01;  // no .0 or .255
    const Address address = 0x0A000000 | low;
    users_by_address_[address] = user;
    return address;
  }

  void CreateDeviceId() {
    EOS_Connect_CreateDeviceIdOptions options{};
    options.ApiVersion = EOS_CONNECT_CREATEDEVICEID_API_LATEST;
    options.DeviceModel = "PC";
    EOS_Connect_CreateDeviceId(connect_, &options, this,
                               [](const EOS_Connect_CreateDeviceIdCallbackInfo* info) {
                                 auto* self = static_cast<EosLink*>(info->ClientData);
                                 // A device ID made on an earlier start is fine.
                                 if (info->ResultCode == EOS_EResult::EOS_Success ||
                                     info->ResultCode == EOS_EResult::EOS_DuplicateNotAllowed) {
                                   self->Login();
                                 } else {
                                   SBX_LOG_WARN("online: EOS device ID: {}",
                                                EOS_EResult_ToString(info->ResultCode));
                                   self->login_failed_ = true;
                                 }
                               });
  }

  void Login() {
    EOS_Connect_Credentials credentials{};
    credentials.ApiVersion = EOS_CONNECT_CREDENTIALS_API_LATEST;
    credentials.Token = nullptr;
    credentials.Type = EOS_EExternalCredentialType::EOS_ECT_DEVICEID_ACCESS_TOKEN;
    EOS_Connect_UserLoginInfo user{};
    user.ApiVersion = EOS_CONNECT_USERLOGININFO_API_LATEST;
    const std::string name = LocalName();
    user.DisplayName = name.c_str();
    EOS_Connect_LoginOptions options{};
    options.ApiVersion = EOS_CONNECT_LOGIN_API_LATEST;
    options.Credentials = &credentials;
    options.UserLoginInfo = &user;
    EOS_Connect_Login(connect_, &options, this, [](const EOS_Connect_LoginCallbackInfo* info) {
      auto* self = static_cast<EosLink*>(info->ClientData);
      if (info->ResultCode == EOS_EResult::EOS_Success) {
        self->LoggedIn(info->LocalUserId);
      } else if (info->ResultCode == EOS_EResult::EOS_InvalidUser) {
        // First start on this PC: make an EOS user for its device ID.
        EOS_Connect_CreateUserOptions create{};
        create.ApiVersion = EOS_CONNECT_CREATEUSER_API_LATEST;
        create.ContinuanceToken = info->ContinuanceToken;
        EOS_Connect_CreateUser(self->connect_, &create, self,
                               [](const EOS_Connect_CreateUserCallbackInfo* created) {
                                 auto* me = static_cast<EosLink*>(created->ClientData);
                                 if (created->ResultCode == EOS_EResult::EOS_Success) {
                                   me->LoggedIn(created->LocalUserId);
                                 } else {
                                   SBX_LOG_WARN("online: EOS create user: {}",
                                                EOS_EResult_ToString(created->ResultCode));
                                   me->login_failed_ = true;
                                 }
                               });
      } else {
        SBX_LOG_WARN("online: EOS login: {}", EOS_EResult_ToString(info->ResultCode));
        self->login_failed_ = true;
      }
    });
  }

  void LoggedIn(EOS_ProductUserId user) {
    const bool first = !local_user_;
    local_user_ = user;
    local_address_ = AddressFor(user);
    if (!first) return;  // a refreshed login
    SBX_LOG_INFO("online: EOS logged in as {} ({})", LocalName(), host::ToString(local_address_));

    EOS_P2P_AddNotifyPeerConnectionRequestOptions request{};
    request.ApiVersion = EOS_P2P_ADDNOTIFYPEERCONNECTIONREQUEST_API_LATEST;
    request.LocalUserId = local_user_;
    request.SocketId = &socket_id_;
    EOS_P2P_AddNotifyPeerConnectionRequest(
        p2p_, &request, this, [](const EOS_P2P_OnIncomingConnectionRequestInfo* info) {
          auto* self = static_cast<EosLink*>(info->ClientData);
          const Address from = self->AddressFor(info->RemoteUserId);
          Log("EOS: {} connecting", host::ToString(from));
          EOS_P2P_AcceptConnectionOptions accept{};
          accept.ApiVersion = EOS_P2P_ACCEPTCONNECTION_API_LATEST;
          accept.LocalUserId = self->local_user_;
          accept.RemoteUserId = info->RemoteUserId;
          accept.SocketId = &self->socket_id_;
          EOS_P2P_AcceptConnection(self->p2p_, &accept);
        });

    EOS_P2P_AddNotifyPeerConnectionClosedOptions closed{};
    closed.ApiVersion = EOS_P2P_ADDNOTIFYPEERCONNECTIONCLOSED_API_LATEST;
    closed.LocalUserId = local_user_;
    closed.SocketId = &socket_id_;
    EOS_P2P_AddNotifyPeerConnectionClosed(
        p2p_, &closed, this, [](const EOS_P2P_OnRemoteConnectionClosedInfo* info) {
          auto* self = static_cast<EosLink*>(info->ClientData);
          Packet lost;
          lost.kind = PacketKind::kPeerLost;
          lost.from = self->AddressFor(info->RemoteUserId);
          Log("EOS: lost {} ({})", host::ToString(lost.from), int(info->Reason));
          self->Push(std::move(lost));
        });
  }

  void Push(Packet&& packet) {
    if (inbox_.size() < kMaxInbox) inbox_.push_back(std::move(packet));
  }

  void ReceivePackets() {
    if (!local_user_) return;
    uint8_t buffer[EOS_P2P_MAX_PACKET_SIZE];
    for (;;) {
      EOS_P2P_GetNextReceivedPacketSizeOptions next{};
      next.ApiVersion = EOS_P2P_GETNEXTRECEIVEDPACKETSIZE_API_LATEST;
      next.LocalUserId = local_user_;
      uint32_t size = 0;
      if (EOS_P2P_GetNextReceivedPacketSize(p2p_, &next, &size) != EOS_EResult::EOS_Success) {
        return;
      }
      EOS_P2P_ReceivePacketOptions receive{};
      receive.ApiVersion = EOS_P2P_RECEIVEPACKET_API_LATEST;
      receive.LocalUserId = local_user_;
      receive.MaxDataSizeBytes = sizeof(buffer);
      EOS_ProductUserId peer = nullptr;
      EOS_P2P_SocketId socket{};
      uint8_t channel = 0;
      uint32_t written = 0;
      if (EOS_P2P_ReceivePacket(p2p_, &receive, &peer, &socket, &channel, buffer, &written) !=
              EOS_EResult::EOS_Success ||
          written < kHeaderSize) {
        continue;
      }
      Packet p;
      p.kind = PacketKind(buffer[0]);
      if (p.kind == PacketKind::kPeerLost || uint8_t(p.kind) > uint8_t(PacketKind::kPeerLost)) {
        continue;
      }
      p.from = AddressFor(peer);
      p.from_port = uint16_t((buffer[1] << 8) | buffer[2]);
      p.to_port = uint16_t((buffer[3] << 8) | buffer[4]);
      p.data.assign(buffer + kHeaderSize, buffer + written);
      Push(std::move(p));
    }
  }

  void CreateLobby() {
    EOS_Lobby_CreateLobbyOptions create{};
    create.ApiVersion = EOS_LOBBY_CREATELOBBY_API_LATEST;
    create.LocalUserId = local_user_;
    create.MaxLobbyMembers = std::max<uint32_t>(2, ad_->max_public + ad_->max_private);
    create.PermissionLevel = EOS_ELobbyPermissionLevel::EOS_LPL_PUBLICADVERTISED;
    create.bPresenceEnabled = EOS_FALSE;
    create.bAllowInvites = EOS_FALSE;
    create.BucketId = kBucket;
    create.bDisableHostMigration = EOS_TRUE;
    create.bEnableRTCRoom = EOS_FALSE;
    create.bEnableJoinById = EOS_FALSE;
    creating_lobby_ = true;
    Log("EOS: creating a lobby");
    EOS_Lobby_CreateLobby(lobby_, &create, this, [](const EOS_Lobby_CreateLobbyCallbackInfo* info) {
      auto* self = static_cast<EosLink*>(info->ClientData);
      self->creating_lobby_ = false;
      if (info->ResultCode != EOS_EResult::EOS_Success) {
        SBX_LOG_WARN("online: EOS create lobby: {}", EOS_EResult_ToString(info->ResultCode));
        return;
      }
      self->lobby_id_ = info->LobbyId;
      Log("EOS: lobby {} created", self->lobby_id_);
      if (self->ad_) {
        self->UpdateLobby();
      } else {
        self->DestroyLobby();  // the session ended while the lobby was being made
      }
    });
  }

  void UpdateLobby() {
    EOS_Lobby_UpdateLobbyModificationOptions modify{};
    modify.ApiVersion = EOS_LOBBY_UPDATELOBBYMODIFICATION_API_LATEST;
    modify.LocalUserId = local_user_;
    modify.LobbyId = lobby_id_.c_str();
    EOS_HLobbyModification modification = nullptr;
    if (EOS_Lobby_UpdateLobbyModification(lobby_, &modify, &modification) !=
        EOS_EResult::EOS_Success) {
      return;
    }
    const SessionAd& ad = *ad_;
    auto add_int = [&](const std::string& key, int64_t value) {
      EOS_Lobby_AttributeData data{};
      data.ApiVersion = EOS_LOBBY_ATTRIBUTEDATA_API_LATEST;
      data.Key = key.c_str();
      data.Value.AsInt64 = value;
      data.ValueType = EOS_ELobbyAttributeType::EOS_AT_INT64;
      EOS_LobbyModification_AddAttributeOptions attribute{};
      attribute.ApiVersion = EOS_LOBBYMODIFICATION_ADDATTRIBUTE_API_LATEST;
      attribute.Attribute = &data;
      attribute.Visibility = EOS_ELobbyAttributeVisibility::EOS_LAT_PUBLIC;
      EOS_LobbyModification_AddAttribute(modification, &attribute);
    };
    auto add_string = [&](const std::string& key, const std::string& value) {
      EOS_Lobby_AttributeData data{};
      data.ApiVersion = EOS_LOBBY_ATTRIBUTEDATA_API_LATEST;
      data.Key = key.c_str();
      data.Value.AsUtf8 = value.c_str();
      data.ValueType = EOS_ELobbyAttributeType::EOS_AT_STRING;
      EOS_LobbyModification_AddAttributeOptions attribute{};
      attribute.ApiVersion = EOS_LOBBYMODIFICATION_ADDATTRIBUTE_API_LATEST;
      attribute.Attribute = &data;
      attribute.Visibility = EOS_ELobbyAttributeVisibility::EOS_LAT_PUBLIC;
      EOS_LobbyModification_AddAttribute(modification, &attribute);
    };
    add_int("protocol", kProtocol);
    add_string("kid", Hex(ad.id, 8));
    add_string("key", Hex(ad.key, 16));
    add_int("max_public", ad.max_public);
    add_int("max_private", ad.max_private);
    add_int("filled_public", ad.filled_public);
    add_int("filled_private", ad.filled_private);
    for (const auto& c : ad.contexts) {
      char key[16];
      std::snprintf(key, sizeof(key), "c%08X", c.id);
      add_int(key, c.value);
    }
    for (const auto& p : ad.properties) {
      char key[16];
      std::snprintf(key, sizeof(key), "p%u_%08X", unsigned(p.size), p.id);
      int64_t value = 0;
      for (uint8_t i = 0; i < p.size; ++i) value = (value << 8) | p.value[i];
      add_int(key, value);
    }

    EOS_Lobby_UpdateLobbyOptions update{};
    update.ApiVersion = EOS_LOBBY_UPDATELOBBY_API_LATEST;
    update.LobbyModificationHandle = modification;
    EOS_Lobby_UpdateLobby(lobby_, &update, this, [](const EOS_Lobby_UpdateLobbyCallbackInfo* info) {
      if (info->ResultCode != EOS_EResult::EOS_Success) {
        SBX_LOG_WARN("online: EOS update lobby: {}", EOS_EResult_ToString(info->ResultCode));
      }
    });
    EOS_LobbyModification_Release(modification);
  }

  void DestroyLobby() {
    EOS_Lobby_DestroyLobbyOptions destroy{};
    destroy.ApiVersion = EOS_LOBBY_DESTROYLOBBY_API_LATEST;
    destroy.LocalUserId = local_user_;
    destroy.LobbyId = lobby_id_.c_str();
    EOS_Lobby_DestroyLobby(lobby_, &destroy, nullptr,
                           [](const EOS_Lobby_DestroyLobbyCallbackInfo*) {});
    Log("EOS: lobby {} closed", lobby_id_);
    lobby_id_.clear();
  }

  std::optional<SessionAd> ReadLobby(EOS_HLobbyDetails details) {
    EOS_LobbyDetails_GetLobbyOwnerOptions owner_options{};
    owner_options.ApiVersion = EOS_LOBBYDETAILS_GETLOBBYOWNER_API_LATEST;
    const EOS_ProductUserId owner = EOS_LobbyDetails_GetLobbyOwner(details, &owner_options);
    if (!owner || UserIdString(owner) == UserIdString(local_user_)) return std::nullopt;

    SessionAd ad;
    ad.host = AddressFor(owner);
    int64_t protocol = -1;
    EOS_LobbyDetails_GetAttributeCountOptions count_options{};
    count_options.ApiVersion = EOS_LOBBYDETAILS_GETATTRIBUTECOUNT_API_LATEST;
    const uint32_t count = EOS_LobbyDetails_GetAttributeCount(details, &count_options);
    for (uint32_t i = 0; i < count; ++i) {
      EOS_LobbyDetails_CopyAttributeByIndexOptions copy{};
      copy.ApiVersion = EOS_LOBBYDETAILS_COPYATTRIBUTEBYINDEX_API_LATEST;
      copy.AttrIndex = i;
      EOS_Lobby_Attribute* attribute = nullptr;
      if (EOS_LobbyDetails_CopyAttributeByIndex(details, &copy, &attribute) !=
              EOS_EResult::EOS_Success ||
          !attribute || !attribute->Data) {
        continue;
      }
      const EOS_Lobby_AttributeData& data = *attribute->Data;
      const std::string key = data.Key ? data.Key : "";
      const bool is_int = data.ValueType == EOS_ELobbyAttributeType::EOS_AT_INT64;
      const int64_t number = is_int ? data.Value.AsInt64 : 0;
      const std::string text =
          data.ValueType == EOS_ELobbyAttributeType::EOS_AT_STRING && data.Value.AsUtf8
              ? data.Value.AsUtf8
              : "";
      unsigned id = 0, size = 0;
      // Keys come back in upper case from the service; compare without case.
      std::string lower = key;
      for (char& ch : lower) ch = char(std::tolower(uint8_t(ch)));
      if (lower == "protocol") protocol = number;
      else if (lower == "kid") FromHex(text, ad.id, 8);
      else if (lower == "key") FromHex(text, ad.key, 16);
      else if (lower == "max_public") ad.max_public = uint8_t(number);
      else if (lower == "max_private") ad.max_private = uint8_t(number);
      else if (lower == "filled_public") ad.filled_public = uint8_t(number);
      else if (lower == "filled_private") ad.filled_private = uint8_t(number);
      else if (is_int && std::sscanf(lower.c_str(), "c%8x", &id) == 1 && lower[0] == 'c') {
        ad.contexts.push_back({id, uint32_t(number)});
      } else if (is_int && lower[0] == 'p' &&
                 std::sscanf(lower.c_str(), "p%u_%8x", &size, &id) == 2 &&
                 (size == 4 || size == 8)) {
        SessionProperty p;
        p.id = id;
        p.size = uint8_t(size);
        for (unsigned b = 0; b < size; ++b) {
          p.value[b] = uint8_t(uint64_t(number) >> (8 * (size - 1 - b)));
        }
        ad.properties.push_back(p);
      }
      EOS_Lobby_Attribute_Release(attribute);
    }
    if (protocol != kProtocol) return std::nullopt;  // another SBX PC version
    return ad;
  }

  Config config_;
  EOS_HPlatform platform_ = nullptr;
  EOS_HConnect connect_ = nullptr;
  EOS_HLobby lobby_ = nullptr;
  EOS_HP2P p2p_ = nullptr;
  EOS_HStats stats_ = nullptr;
  EOS_HLeaderboards leaderboards_ = nullptr;
  std::deque<std::function<void()>> queries_;
  bool querying_ = false;
  EOS_P2P_SocketId socket_id_{};
  EOS_ProductUserId local_user_ = nullptr;
  Address local_address_ = kLoopback;
  bool login_failed_ = false;
  std::map<Address, EOS_ProductUserId> users_by_address_;
  std::deque<Packet> inbox_;
  std::optional<SessionAd> ad_;
  std::string lobby_id_;
  bool creating_lobby_ = false;
  bool warned_size_ = false;
};

}  // namespace

std::unique_ptr<Link> MakeEosLink() {
  const auto config = ReadConfig();
  if (!config || !config->Complete()) {
    SBX_LOG_WARN("online: {} is missing or incomplete (product_id, sandbox_id, deployment_id, "
                 "client_id, client_secret)",
                 ConfigPath().string());
    return nullptr;
  }
  auto link = std::make_unique<EosLink>(*config);
  if (!link->Start()) return nullptr;
  return link;
}

}  // namespace sbx::online

#else  // !SBX_HAS_EOS

namespace sbx::online {
std::unique_ptr<Link> MakeEosLink() { return nullptr; }
}  // namespace sbx::online

#endif
