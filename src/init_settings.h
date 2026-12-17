// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_INIT_SETTINGS_H
#define BITCOIN_INIT_SETTINGS_H

#include <addrman.h>
#include <banman.h>
#include <blockfilter.h>
#include <common/args.h>
#include <common/setting.h>
#include <httpserver.h>
#include <index/blockfilterindex.h>
#include <index/coinstatsindex.h>
#include <index/txindex.h>
#include <index/txospenderindex.h>
#include <init.h>
#include <ipc/types.h>
#include <mapport.h>
#include <net.h>
#include <net_processing.h>
#include <node/settings.h>
#include <policy/fees/block_policy_estimator.h>
#include <policy/policy.h>
#include <policy/settings.h>
#include <rpc/util.h>
#include <torcontrol.h>
#include <util/string.h>

#include <string>
#include <vector>

namespace settings {

using NatPmp = common::Setting<
    "-natpmp", bool, common::SettingOptions{.legacy = true},
    "Use PCP or NAT-PMP to map the listening port (default: %u)">
    ::Default<DEFAULT_NATPMP>
    ::Category<OptionsCategory::CONNECTION>;

using CheckAddrMan = common::Setting<
    "-checkaddrman=<n>", int64_t, common::SettingOptions{.legacy = true, .debug_only = true},
    "Run addrman consistency checks every <n> operations. Use 0 to disable. (default: %u)">
    ::HelpArgs<DEFAULT_ADDRMAN_CONSISTENCY_CHECKS>
    ::Category<OptionsCategory::DEBUG_TEST>;

using RpcCookieFile = common::Setting<
    "-rpccookiefile=<loc>", fs::path, common::SettingOptions{.legacy = true},
    "Location of the auth cookie. Relative paths will be prefixed by a net-specific datadir location. (default: data dir)">
    ::Category<OptionsCategory::RPC>;

using RpcPassword = common::Setting<
    "-rpcpassword=<pw>", std::string, common::SettingOptions{.legacy = true, .sensitive = true},
    "Password for JSON-RPC connections">
    ::Category<OptionsCategory::RPC>;

using Conf = common::Setting<
    "-conf=<file>", std::string, common::SettingOptions{.legacy = true},
    "Specify path to read-only configuration file. Relative paths will be prefixed by datadir location (only useable from command line, not configuration file) (default: %s)">
    ::HelpFn<[](const auto& help) { return help.Format(BITCOIN_CONF_FILENAME); }>;

using RpcCookiePerms = common::Setting<
    "-rpccookieperms=<readable-by>", std::optional<std::string>, common::SettingOptions{.legacy = true},
    "Set permissions on the RPC auth cookie file so that it is readable by [owner|group|all] (default: owner [via umask 0077])">
    ::Category<OptionsCategory::RPC>;

using Version = common::Setting<
    "-version", bool, common::SettingOptions{.legacy = true},
    "Print version and exit">;

using DataDir = common::Setting<
    "-datadir=<dir>", std::string, common::SettingOptions{.legacy = true, .allow_disabled = false},
    "Specify data directory">;

using IpcBind = common::Setting<
    "-ipcbind=<address>", std::vector<std::string>, common::SettingOptions{.legacy = true},
    "Bind to Unix socket address and listen for incoming connections. Valid address values are \"unix\" to listen on the default path, <datadir>/node.sock, or \"unix:/custom/path\" to specify a custom path. Append \",max-connections=8\", for example \"unix:/custom/path,max-connections=8\", to limit the number of simultaneous connections on that address (default: %d, maximum: %d). Can be specified multiple times to listen on multiple paths. Default behavior is not to listen on any path. If relative paths are specified, they are interpreted relative to the network data directory. If paths include any parent directory components and the parent directories do not exist, they will be created. Enabling this gives local processes that can access the socket unauthenticated RPC access, so it's important to choose a path with secure permissions if customizing this.">
    ::HelpArgs<ipc::DEFAULT_MAX_CONNECTIONS, ipc::MAX_CONNECTIONS>
    ::Category<OptionsCategory::IPC>;

using Daemon = common::Setting<
    "-daemon", bool, common::SettingOptions{.legacy = true},
    "Run in the background as a daemon and accept commands (default: %d)">
    ::HelpArgs<DEFAULT_DAEMON>;

using FastPrune = common::Setting<
    "-fastprune", std::optional<bool>, common::SettingOptions{.legacy = true, .debug_only = true},
    "Use smaller block files and lower minimum prune height for testing purposes">
    ::Category<OptionsCategory::DEBUG_TEST>;

using Test = common::Setting<
    "-test=<option>", std::vector<std::string>, common::SettingOptions{.legacy = true, .debug_only = true},
    "Pass a test-only option. Options include : %s.">
    ::HelpFn<[](const auto& help) { return help.Format(util::Join(TEST_OPTIONS_DOC, ", ")); }>
    ::Category<OptionsCategory::DEBUG_TEST>;

using RpcBind = common::Setting<
    "-rpcbind=<addr>[:port]", std::vector<std::string>, common::SettingOptions{.legacy = true, .network_only = true},
    "Bind to given address to listen for JSON-RPC connections. Do not expose the RPC server to untrusted networks such as the public internet! This option is ignored unless -rpcallowip is also passed. Port is optional and overrides -rpcport. Use [host]:port notation for IPv6. This option can be specified multiple times (default: 127.0.0.1 and ::1 i.e., localhost)">
    ::Category<OptionsCategory::RPC>;

using RpcMaxConnections = common::Setting<
    "-rpcmaxconnections=<n>", int, common::SettingOptions{.legacy = true},
    "The maximum number of connected HTTP clients (default: %d)">
    ::Default<DEFAULT_MAX_HTTP_CONNECTIONS>
    ::Category<OptionsCategory::RPC>;

using BlocksDir = common::Setting<
    "-blocksdir=<dir>", std::string, common::SettingOptions{.legacy = true},
    "Specify directory to hold blocks subdirectory for *.dat files (default: <datadir>)">;

using BlockNotify = common::Setting<
    "-blocknotify=<cmd>", std::string, common::SettingOptions{.legacy = true},
    "Execute command when the best block changes (%s in cmd is replaced by block hash). Not run for blocks connected during initial block download or reindexing.">;

using BlocksOnly = common::Setting<
    "-blocksonly", std::optional<bool>, common::SettingOptions{.legacy = true},
    "Whether to reject transactions from network peers. Disables automatic broadcast and rebroadcast of transactions, unless the source peer has the 'forcerelay' permission. RPC transactions are not affected. (default: %u)">
    ::HelpArgs<DEFAULT_BLOCKSONLY>;

using CoinStatsIndex = common::Setting<
    "-coinstatsindex", bool, common::SettingOptions{.legacy = true},
    "Maintain coinstats index used by the gettxoutsetinfo RPC (default: %u)">
    ::Default<DEFAULT_COINSTATSINDEX>;

using IncludeConf = common::Setting<
    "-includeconf=<file>", common::Unused, common::SettingOptions{.legacy = true},
    "Specify additional configuration file, relative to the -datadir path (only useable from configuration file, not command line)">;

using LoadBlock = common::Setting<
    "-loadblock=<file>", std::vector<std::string>, common::SettingOptions{.legacy = true},
    "Imports blocks from an external file on startup. Obfuscated blocks are not supported.">;

using Pid = common::Setting<
    "-pid=<file>", fs::path, common::SettingOptions{.legacy = true},
    "Specify pid file. Relative paths will be prefixed by a net-specific datadir location. (default: %s)">
    ::DefaultFn<[] { return BITCOIN_PID_FILENAME; }>;

using Prune = common::Setting<
    "-prune=<n>", std::optional<int64_t>, common::SettingOptions{.legacy = true},
    "Reduce storage requirements by enabling pruning (deleting) of old blocks. This allows the pruneblockchain RPC to be called to delete specific blocks and enables automatic pruning of old blocks if a target size in MiB is provided. This mode is incompatible with -txindex. "
            "Warning: Reverting this setting requires re-downloading the entire blockchain. Wallets and indexes should be loaded at startup and kept active while pruning is enabled so they stay synchronized before old block data is deleted; wallets or indexes that fall behind pruned data may require a reindex. "
            "(default: 0 = disable pruning blocks, 1 = allow manual pruning via RPC, >=%u = automatically prune block files to stay under the specified target size in MiB)">
    ::HelpArgs<MIN_DISK_SPACE_FOR_BLOCK_FILES / 1_MiB>;

using ReIndex = common::Setting<
    "-reindex", bool, common::SettingOptions{.legacy = true},
    "If enabled, wipe chain state and block index, and rebuild them from blk*.dat files on disk. Also wipe and rebuild other optional indexes that are active. If an assumeutxo snapshot was loaded, its chainstate will be wiped as well. The snapshot can then be reloaded via RPC.">;

using ReIndexChainstate = common::Setting<
    "-reindex-chainstate", bool, common::SettingOptions{.legacy = true},
    "If enabled, wipe chain state, and rebuild it from blk*.dat files on disk. If an assumeutxo snapshot was loaded, its chainstate will be wiped as well. The snapshot can then be reloaded via RPC.">;

using StartupNotify = common::Setting<
    "-startupnotify=<cmd>", std::string, common::SettingOptions{.legacy = true},
    "Execute command on startup.">;

using ShutdownNotify = common::Setting<
    "-shutdownnotify=<cmd>", std::vector<std::string>, common::SettingOptions{.legacy = true},
    "Execute command immediately before beginning shutdown. The need for shutdown may be urgent, so be careful not to delay it long (if the command doesn't require interaction with the server, consider having it fork into the background).">;

using TxIndex = common::Setting<
    "-txindex", bool, common::SettingOptions{.legacy = true},
    "Maintain a full transaction index, used by the getrawtransaction rpc call (default: %u)">
    ::Default<DEFAULT_TXINDEX>;

using TxoSpenderIndex = common::Setting<
    "-txospenderindex", bool, common::SettingOptions{.legacy = true},
    "Maintain a transaction output spender index, used by the gettxspendingprevout rpc call (default: %u)">
    ::Default<DEFAULT_TXOSPENDERINDEX>;

using BlockFilterIndex = common::Setting<
    "-blockfilterindex=<type>", std::vector<std::string>, common::SettingOptions{.legacy = true},
    "Maintain an index of compact filters by block (default: %s, values: %s). If <type> is not supplied or if <type> = 1, indexes for all known types are enabled.">
    ::HelpFn<[](const auto& help) { return help.Format(DEFAULT_BLOCKFILTERINDEX, ListBlockFilterTypes()); }>;

using AddNode = common::Setting<
    "-addnode=<ip>", std::vector<std::string>, common::SettingOptions{.legacy = true, .network_only = true},
    "Add a node to connect to and attempt to keep the connection open (see the addnode RPC help for more info). This option can be specified multiple times to add multiple nodes; connections are limited to %u at a time and are counted separately from the -maxconnections limit.">
    ::HelpArgs<MAX_ADDNODE_CONNECTIONS>
    ::Category<OptionsCategory::CONNECTION>;

using AsMap = common::Setting<
    "-asmap=<file>", fs::path, common::SettingOptions{.legacy = true},
    "Specify asn mapping used for bucketing of the peers. Relative paths will be prefixed by the net-specific datadir location.%s">
    ::HelpFn<[](const auto& help, const auto& embedded_asmap_doc) { return help.Format(embedded_asmap_doc); }>
    ::Category<OptionsCategory::CONNECTION>;

using BanTime = common::Setting<
    "-bantime=<n>", int64_t, common::SettingOptions{.legacy = true},
    "Default duration (in seconds) of manually configured bans (default: %u)">
    ::Default<DEFAULT_MISBEHAVING_BANTIME>
    ::Category<OptionsCategory::CONNECTION>;

using Bind = common::Setting<
    "-bind=<addr>[:<port>][=onion]", std::vector<std::string>, common::SettingOptions{.legacy = true, .network_only = true},
    "Bind to given address and always listen on it (default: 0.0.0.0). Use [host]:port notation for IPv6. Append =onion to tag any incoming connections to that address and port as incoming Tor connections (default: 127.0.0.1:%u=onion, testnet3: 127.0.0.1:%u=onion, testnet4: 127.0.0.1:%u=onion, signet: 127.0.0.1:%u=onion, regtest: 127.0.0.1:%u=onion)">
    ::HelpFn<[](const auto& help, const auto& defaultChainParams, const auto& testnetChainParams, const auto& testnet4ChainParams, const auto& signetChainParams, const auto& regtestChainParams) { return help.Format(defaultChainParams->GetDefaultPort() + 1, testnetChainParams->GetDefaultPort() + 1, testnet4ChainParams->GetDefaultPort() + 1, signetChainParams->GetDefaultPort() + 1, regtestChainParams->GetDefaultPort() + 1); }>
    ::Category<OptionsCategory::CONNECTION>;

using CjdnsReachable = common::Setting<
    "-cjdnsreachable", bool, common::SettingOptions{.legacy = true},
    "If set, then this host is configured for CJDNS (connecting to fc00::/8 addresses would lead us to the CJDNS network, see doc/cjdns.md) (default: 0)">
    ::Category<OptionsCategory::CONNECTION>;

using Connect = common::Setting<
    "-connect=<ip>", std::vector<std::string>, common::SettingOptions{.legacy = true, .network_only = true},
    "Connect only to the specified node; -noconnect disables automatic connections (the rules for this peer are the same as for -addnode). This option can be specified multiple times to connect to multiple nodes.">
    ::Category<OptionsCategory::CONNECTION>;

using Discover = common::Setting<
    "-discover", bool, common::SettingOptions{.legacy = true},
    "Discover own IP addresses (default: 1 when listening and no -externalip or -proxy)">
    ::Default<true>
    ::HelpArgs<>
    ::Category<OptionsCategory::CONNECTION>;

using Dns = common::Setting<
    "-dns", bool, common::SettingOptions{.legacy = true},
    "Allow DNS lookups for -addnode, -seednode and -connect (default: %u)">
    ::Default<DEFAULT_NAME_LOOKUP>
    ::Category<OptionsCategory::CONNECTION>;

using DnsSeed = common::Setting<
    "-dnsseed", std::optional<bool>, common::SettingOptions{.legacy = true},
    "Query for peer addresses via DNS lookup, if low on addresses (default: %u unless -connect used or -maxconnections=0)">
    ::HelpArgs<DEFAULT_DNSSEED>
    ::Category<OptionsCategory::CONNECTION>;

using ExternalIp = common::Setting<
    "-externalip=<ip>", std::vector<std::string>, common::SettingOptions{.legacy = true},
    "Specify your own public address">
    ::Category<OptionsCategory::CONNECTION>;

using ForceDnsSeed = common::Setting<
    "-forcednsseed", bool, common::SettingOptions{.legacy = true},
    "Always query for peer addresses via DNS lookup (default: %u)">
    ::Default<DEFAULT_FORCEDNSSEED>
    ::Category<OptionsCategory::CONNECTION>;

using Listen = common::Setting<
    "-listen", bool, common::SettingOptions{.legacy = true},
    "Accept connections from outside (default: %u if no -proxy, -connect or -maxconnections=0)">
    ::Default<DEFAULT_LISTEN>
    ::Category<OptionsCategory::CONNECTION>;

using ListenOnion = common::Setting<
    "-listenonion", bool, common::SettingOptions{.legacy = true},
    "Automatically create Tor onion service (default: %d)">
    ::Default<DEFAULT_LISTEN_ONION>
    ::Category<OptionsCategory::CONNECTION>;

using MaxConnections = common::Setting<
    "-maxconnections=<n>", int64_t, common::SettingOptions{.legacy = true},
    "Maintain at most <n> automatic connections to peers (default: %u, maximum: %u). %u slots of these are reserved for outgoing connections. See -inboundrelaypercent for more information about limits applied to transaction relay inbound peers. "
                                                    "This limit does not apply to connections manually added via -addnode or the addnode RPC, which have a separate limit of %u. "
                                                    "It does not apply to short-lived private broadcast connections either, which have a separate limit of %u.">
    ::Default<DEFAULT_MAX_PEER_CONNECTIONS>
    ::HelpArgs<DEFAULT_MAX_PEER_CONNECTIONS, MAX_PEER_CONNECTIONS, MAX_OUTBOUND_FULL_RELAY_CONNECTIONS + MAX_BLOCK_RELAY_ONLY_CONNECTIONS + MAX_FEELER_CONNECTIONS, MAX_ADDNODE_CONNECTIONS, MAX_PRIVATE_BROADCAST_CONNECTIONS>
    ::Category<OptionsCategory::CONNECTION>;

using InboundRelayPercent = common::Setting<
    "-inboundrelaypercent=<n>", int64_t, common::SettingOptions{.legacy = true},
    "Permit a maximum percent of inbound connections to relay transactions, to limit memory utilization (0 to 100, default: %u).">
    ::Default<DEFAULT_FULL_RELAY_INBOUND_PCT>
    ::Category<OptionsCategory::CONNECTION>;

using MaxReceiveBuffer = common::Setting<
    "-maxreceivebuffer=<n>", int64_t, common::SettingOptions{.legacy = true},
    "Maximum per-connection receive buffer, <n>*1000 bytes (default: %u)">
    ::Default<DEFAULT_MAXRECEIVEBUFFER>
    ::Category<OptionsCategory::CONNECTION>;

using MaxSendBuffer = common::Setting<
    "-maxsendbuffer=<n>", int64_t, common::SettingOptions{.legacy = true},
    "Maximum per-connection memory usage for the send buffer, <n>*1000 bytes (default: %u)">
    ::Default<DEFAULT_MAXSENDBUFFER>
    ::Category<OptionsCategory::CONNECTION>;

using MaxUploadTarget = common::Setting<
    "-maxuploadtarget=<n>", std::string, common::SettingOptions{.legacy = true},
    "Tries to keep outbound traffic under the given target per 24h. Limit does not apply to peers with 'download' permission or blocks created within past week. 0 = no limit (default: %s). Optional suffix units [k|K|m|M|g|G|t|T] (default: M). Lowercase is 1000 base while uppercase is 1024 base">
    ::HelpFn<[](const auto& help) { return help.Format(DEFAULT_MAX_UPLOAD_TARGET); }>
    ::Category<OptionsCategory::CONNECTION>;

using Onion = common::Setting<
    ONION_SUMMARY, std::string, common::SettingOptions{.legacy = true},
    "Use separate SOCKS5 proxy to reach peers via Tor onion services, set -noonion to disable (default: -proxy)%s">
    ::HelpArgs<ONION_UNIX_HELP>
    ::Category<OptionsCategory::CONNECTION>;

using I2pSam = common::Setting<
    "-i2psam=<ip:port>", std::string, common::SettingOptions{.legacy = true},
    "I2P SAM proxy to reach I2P peers and accept I2P connections">
    ::Category<OptionsCategory::CONNECTION>;

using I2pAcceptIncoming = common::Setting<
    "-i2pacceptincoming", bool, common::SettingOptions{.legacy = true},
    "Whether to accept inbound I2P connections (default: %i). Ignored if -i2psam is not set. Listening for inbound I2P connections is done through the SAM proxy, not by binding to a local address and port.">
    ::Default<DEFAULT_I2P_ACCEPT_INCOMING>
    ::Category<OptionsCategory::CONNECTION>;

using OnlyNet = common::Setting<
    "-onlynet=<net>", std::vector<std::string>, common::SettingOptions{.legacy = true},
    "Make automatic outbound connections only to network <net> (%s). Inbound and manual connections are not affected by this option. It can be specified multiple times to allow multiple networks.">
    ::HelpFn<[](const auto& help) { return help.Format(util::Join(GetNetworkNames(), ", ")); }>
    ::Category<OptionsCategory::CONNECTION>;

using V2Transport = common::Setting<
    "-v2transport", bool, common::SettingOptions{.legacy = true},
    "Support v2 transport (default: %u)">
    ::Default<DEFAULT_V2_TRANSPORT>
    ::Category<OptionsCategory::CONNECTION>;

using PeerBloomFilters = common::Setting<
    "-peerbloomfilters", bool, common::SettingOptions{.legacy = true},
    "Support filtering of blocks and transaction with bloom filters (default: %u)">
    ::Default<DEFAULT_PEERBLOOMFILTERS>
    ::Category<OptionsCategory::CONNECTION>;

using PeerBlockFilters = common::Setting<
    "-peerblockfilters", bool, common::SettingOptions{.legacy = true},
    "Serve compact block filters to peers per BIP 157 (default: %u)">
    ::Default<DEFAULT_PEERBLOCKFILTERS>
    ::Category<OptionsCategory::CONNECTION>;

using Port = common::Setting<
    "-port=<port>", int64_t, common::SettingOptions{.legacy = true, .network_only = true},
    "Listen for connections on <port> (default: %u, testnet3: %u, testnet4: %u, signet: %u, regtest: %u). Not relevant for I2P (see doc/i2p.md). If set to a value x, the default onion listening port will be set to x+1.">
    ::HelpFn<[](const auto& help, const auto& defaultChainParams, const auto& testnetChainParams, const auto& testnet4ChainParams, const auto& signetChainParams, const auto& regtestChainParams) { return help.Format(defaultChainParams->GetDefaultPort(), testnetChainParams->GetDefaultPort(), testnet4ChainParams->GetDefaultPort(), signetChainParams->GetDefaultPort(), regtestChainParams->GetDefaultPort()); }>
    ::Category<OptionsCategory::CONNECTION>;

using Proxy = common::Setting<
    PROXY_SUMMARY, std::vector<std::string>, common::SettingOptions{.legacy = true, .allow_enabled = false},
    "%s">
    ::HelpFn<[](const auto& help, const auto& proxy_doc) { return help.Format(proxy_doc); }>
    ::Category<OptionsCategory::CONNECTION>;

using ProxyRandomize = common::Setting<
    "-proxyrandomize", bool, common::SettingOptions{.legacy = true},
    "Randomize credentials for every proxy connection. This enables Tor stream isolation (default: %u)">
    ::Default<DEFAULT_PROXYRANDOMIZE>
    ::Category<OptionsCategory::CONNECTION>;

using SeedNode = common::Setting<
    "-seednode=<ip>", std::vector<std::string>, common::SettingOptions{.legacy = true},
    "Connect to a node to retrieve peer addresses, and disconnect. This option can be specified multiple times to connect to multiple nodes. During startup, seednodes will be tried before dnsseeds.">
    ::Category<OptionsCategory::CONNECTION>;

using NetworkActive = common::Setting<
    "-networkactive", bool, common::SettingOptions{.legacy = true},
    "Enable all P2P network activity (default: 1). Can be changed by the setnetworkactive RPC command">
    ::Default<true>
    ::HelpArgs<>
    ::Category<OptionsCategory::CONNECTION>;

using Timeout = common::Setting<
    "-timeout=<n>", int64_t, common::SettingOptions{.legacy = true},
    "Specify socket connection timeout in milliseconds. If an initial attempt to connect is unsuccessful after this amount of time, drop it (minimum: 1, default: %d)">
    ::Default<DEFAULT_CONNECT_TIMEOUT>
    ::Category<OptionsCategory::CONNECTION>;

using PeerTimeout = common::Setting<
    "-peertimeout=<n>", int64_t, common::SettingOptions{.legacy = true, .debug_only = true},
    "Specify a p2p connection timeout delay in seconds. After connecting to a peer, wait this amount of time before considering disconnection based on inactivity (minimum: 1, default: %d)">
    ::Default<DEFAULT_PEER_CONNECT_TIMEOUT>
    ::Category<OptionsCategory::CONNECTION>;

using TorControl = common::Setting<
    "-torcontrol=<ip>:<port>", std::string, common::SettingOptions{.legacy = true},
    "Tor control host and port to use if onion listening enabled (default: %s). If no port is specified, the default port of %i will be used.">
    ::DefaultFn<[] { return DEFAULT_TOR_CONTROL; }>
    ::HelpFn<[](const auto& help) { return help.Format(DEFAULT_TOR_CONTROL, DEFAULT_TOR_CONTROL_PORT); }>
    ::Category<OptionsCategory::CONNECTION>;

using TorPassword = common::Setting<
    "-torpassword=<pass>", std::string, common::SettingOptions{.legacy = true, .sensitive = true},
    "Tor control port password (default: empty)">
    ::Category<OptionsCategory::CONNECTION>;

using WhiteBind = common::Setting<
    "-whitebind=<[permissions@]addr>", std::vector<std::string>, common::SettingOptions{.legacy = true},
    "Bind to the given address and add permission flags to the peers connecting to it. "
        "Use [host]:port notation for IPv6. Allowed permissions: %s. "
        "Specify multiple permissions separated by commas (default: download,noban,mempool,relay). Can be specified multiple times.">
    ::HelpFn<[](const auto& help) { return help.Format(util::Join(NET_PERMISSIONS_DOC, ", ")); }>
    ::Category<OptionsCategory::CONNECTION>;

using WhiteList = common::Setting<
    "-whitelist=<[permissions@]IP address or network>", std::vector<std::string>, common::SettingOptions{.legacy = true},
    "Add permission flags to the peers using the given IP address (e.g. 1.2.3.4) or "
        "CIDR-notated network (e.g. 1.2.3.0/24). Uses the same permissions as "
        "-whitebind. "
        "Additional flags \"in\" and \"out\" control whether permissions apply to incoming connections and/or manual (default: incoming only). "
        "Can be specified multiple times.">
    ::Category<OptionsCategory::CONNECTION>;

using CheckBlocks = common::Setting<
    "-checkblocks=<n>", int64_t, common::SettingOptions{.legacy = true, .debug_only = true},
    "How many blocks to check at startup (default: %u, 0 = all)">
    ::Default<DEFAULT_CHECKBLOCKS>
    ::Category<OptionsCategory::DEBUG_TEST>;

using CheckLevel = common::Setting<
    "-checklevel=<n>", int64_t, common::SettingOptions{.legacy = true, .debug_only = true},
    "How thorough the block verification of -checkblocks is: %s (0-4, default: %u)">
    ::Default<DEFAULT_CHECKLEVEL>
    ::HelpFn<[](const auto& help) { return help.Format(util::Join(CHECKLEVEL_DOC, ", "), DEFAULT_CHECKLEVEL); }>
    ::Category<OptionsCategory::DEBUG_TEST>;

using CheckPoints = common::Setting<
    "-checkpoints", bool, common::SettingOptions{.legacy = true},
    "">
    ::Category<OptionsCategory::HIDDEN>;

using StopAfterBlockImport = common::Setting<
    "-stopafterblockimport", bool, common::SettingOptions{.legacy = true, .debug_only = true},
    "Stop running after importing blocks from disk (default: %u)">
    ::Default<DEFAULT_STOPAFTERBLOCKIMPORT>
    ::Category<OptionsCategory::DEBUG_TEST>;

using LimitAncestorSize = common::Setting<
    "-limitancestorsize", int64_t, common::SettingOptions{.legacy = true},
    "">
    ::Category<OptionsCategory::HIDDEN>;

using LimitDescendantSize = common::Setting<
    "-limitdescendantsize", int64_t, common::SettingOptions{.legacy = true},
    "">
    ::Category<OptionsCategory::HIDDEN>;

using CaptureMessages = common::Setting<
    "-capturemessages", std::optional<bool>, common::SettingOptions{.legacy = true, .debug_only = true},
    "Capture all P2P messages to disk">
    ::Category<OptionsCategory::DEBUG_TEST>;

using MockTime = common::Setting<
    "-mocktime=<n>", std::optional<int64_t>, common::SettingOptions{.legacy = true, .debug_only = true},
    "Replace actual time with %s (default: 0)">
    ::HelpFn<[](const auto& help) { return help.Format(UNIX_EPOCH_TIME); }>
    ::Category<OptionsCategory::DEBUG_TEST>;

using UaComment = common::Setting<
    "-uacomment=<cmt>", std::vector<std::string>, common::SettingOptions{.legacy = true},
    "Append comment to the user agent string">
    ::Category<OptionsCategory::DEBUG_TEST>;

using AcceptStaleFeeEstimates = common::Setting<
    "-acceptstalefeeestimates", bool, common::SettingOptions{.legacy = true, .debug_only = true},
    "Read fee estimates even if they are stale (%sdefault: %u) fee estimates are considered stale if they are %s hours old">
    ::Default<DEFAULT_ACCEPT_STALE_FEE_ESTIMATES>
    ::HelpFn<[](const auto& help) { return help.Format("regtest only; ", DEFAULT_ACCEPT_STALE_FEE_ESTIMATES, Ticks<std::chrono::hours>(MAX_FILE_AGE)); }>
    ::Category<OptionsCategory::DEBUG_TEST>;

using BytesPerSigOp = common::Setting<
    "-bytespersigop", int64_t, common::SettingOptions{.legacy = true},
    "Equivalent bytes per sigop in transactions for relay and mining (default: %u)">
    ::DefaultFn<[] { return nBytesPerSigOp; }>
    ::HelpArgs<DEFAULT_BYTES_PER_SIGOP>
    ::Category<OptionsCategory::NODE_RELAY>;

using PrivateBroadcast = common::Setting<
    "-privatebroadcast", std::optional<bool>, common::SettingOptions{.legacy = true},
    "EXPERIMENTAL: Broadcast transactions submitted via sendrawtransaction RPC using short-lived "
                       "connections through the Tor or I2P networks, without putting them in the mempool first. "
                       "This provides best-effort concealment of the transaction's origin. "
                       "Transactions submitted through the wallet are not affected by this option "
                       "(default: %u)">
    ::HelpArgs<DEFAULT_PRIVATE_BROADCAST>
    ::Category<OptionsCategory::NODE_RELAY>;

using WhiteListForceRelay = common::Setting<
    "-whitelistforcerelay", bool, common::SettingOptions{.legacy = true},
    "Add 'forcerelay' permission to whitelisted peers with default permissions. This will relay transactions even if the transactions were already in the mempool. (default: %d)">
    ::Default<DEFAULT_WHITELISTFORCERELAY>
    ::Category<OptionsCategory::NODE_RELAY>;

using WhiteListRelay = common::Setting<
    "-whitelistrelay", bool, common::SettingOptions{.legacy = true},
    "Add 'relay' permission to whitelisted peers with default permissions. This will accept relayed transactions even when not relaying transactions (default: %d)">
    ::Default<DEFAULT_WHITELISTRELAY>
    ::Category<OptionsCategory::NODE_RELAY>;

using Rest = common::Setting<
    "-rest", bool, common::SettingOptions{.legacy = true},
    "Accept public REST requests (default: %u)">
    ::Default<DEFAULT_REST_ENABLE>
    ::Category<OptionsCategory::RPC>;

using Server = common::Setting<
    "-server", bool, common::SettingOptions{.legacy = true},
    "Accept command line and JSON-RPC commands">
    ::Category<OptionsCategory::RPC>;

using ChooseDataDirHidden = common::Setting<
    "-choosedatadir", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using LangHidden = common::Setting<
    "-lang=<lang>", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using MinHidden = common::Setting<
    "-min", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using ResetGuiSettingsHidden = common::Setting<
    "-resetguisettings", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using SplashHidden = common::Setting<
    "-splash", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using UiPlatformHidden = common::Setting<
    "-uiplatform", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

} // namespace settings

#endif // BITCOIN_INIT_SETTINGS_H
