// Copyright (c) 2023-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <chainparams.h>
#include <compat/compat.h>
#include <net.h>
#include <net_processing.h>
#include <netaddress.h>
#include <netbase.h>
#include <netgroup.h>
#include <node/connection_types.h>
#include <node/protocol_version.h>
#include <protocol.h>
#include <random.h>
#include <test/util/logging.h>
#include <test/util/net.h>
#include <test/util/random.h>
#include <test/util/setup_common.h>
#include <tinyformat.h>
#include <util/chaintype.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <boost/test/unit_test.hpp>

struct LogIPsTestingSetup : public TestingSetup {
    LogIPsTestingSetup()
        : TestingSetup{ChainType::MAIN, {.extra_args = {"-logips"}}} {}
};

BOOST_FIXTURE_TEST_SUITE(net_peer_connection_tests, LogIPsTestingSetup)

static CService ip(uint32_t i)
{
    struct in_addr s;
    s.s_addr = i;
    return CService{CNetAddr{s}, Params().GetDefaultPort()};
}

struct PeerTest : LogIPsTestingSetup {
/** Create a peer and connect to it. If the optional `address` (IP/CJDNS only) isn't passed, a random address is created. */
void AddPeer(NodeId& id, std::vector<CNode*>& nodes, PeerManager& peerman, ConnmanTestMsg& connman, ConnectionType conn_type, bool onion_peer = false, std::optional<std::string> address = std::nullopt)
{
    CAddress addr{};

    if (address.has_value()) {
        addr = CAddress{MaybeFlipIPv6toCJDNS(LookupNumeric(address.value(), Params().GetDefaultPort())), NODE_NONE};
    } else if (onion_peer) {
        auto tor_addr{m_rng.randbytes(ADDR_TORV3_SIZE)};
        BOOST_REQUIRE(addr.SetSpecial(OnionToString(tor_addr)));
    }

    while (!addr.IsLocal() && !addr.IsRoutable()) {
        addr = CAddress{ip(m_rng.randbits(32)), NODE_NONE};
    }

    BOOST_REQUIRE(addr.IsValid());

    const bool inbound_onion{onion_peer && conn_type == ConnectionType::INBOUND};

    nodes.emplace_back(new CNode{++id,
                                 /*sock=*/nullptr,
                                 addr,
                                 /*nKeyedNetGroupIn=*/0,
                                 /*nLocalHostNonceIn=*/0,
                                 CAddress{},
                                 /*addrNameIn=*/"",
                                 conn_type,
                                 /*inbound_onion=*/inbound_onion,
                                 /*network_key=*/0});
    CNode& node = *nodes.back();
    node.SetCommonVersion(PROTOCOL_VERSION);

    peerman.InitializeNode(node, ServiceFlags(NODE_NETWORK | NODE_WITNESS));
    node.fSuccessfullyConnected = true;

    connman.AddTestNode(node);
}
}; // struct PeerTest

BOOST_FIXTURE_TEST_CASE(test_addnode_getaddednodeinfo_and_connection_detection, PeerTest)
{
    auto connman = std::make_unique<ConnmanTestMsg>(0x1337, 0x1337, *m_node.addrman, *m_node.netgroupman, Params());
    auto peerman = PeerManager::make(*connman, *m_node.addrman, nullptr, *m_node.chainman, *m_node.mempool, *m_node.warnings, {});
    NodeId id{0};
    std::vector<CNode*> nodes;

    // Connect a localhost peer.
    {
        ASSERT_DEBUG_LOG("Added connection to 127.0.0.1:8333 peer=1");
        AddPeer(id, nodes, *peerman, *connman, ConnectionType::MANUAL, /*onion_peer=*/false, /*address=*/"127.0.0.1");
        BOOST_REQUIRE(nodes.back() != nullptr);
    }

    // Call ConnectNode(), which is also called by RPC addnode onetry, for a localhost
    // address that resolves to multiple IPs, including that of the connected peer.
    // The connection attempt should consistently fail due to the check in ConnectNode().
    for (int i = 0; i < 10; ++i) {
        ASSERT_DEBUG_LOG("Not opening a connection to localhost, already connected to 127.0.0.1:8333");
        BOOST_CHECK(!connman->ConnectNodePublic(*peerman, "localhost", ConnectionType::MANUAL));
    }

    // Add 3 more peer connections.
    AddPeer(id, nodes, *peerman, *connman, ConnectionType::OUTBOUND_FULL_RELAY);
    AddPeer(id, nodes, *peerman, *connman, ConnectionType::BLOCK_RELAY, /*onion_peer=*/true);
    AddPeer(id, nodes, *peerman, *connman, ConnectionType::INBOUND);

    // Add a CJDNS peer connection.
    AddPeer(id, nodes, *peerman, *connman, ConnectionType::INBOUND, /*onion_peer=*/false,
            /*address=*/"[fc00:3344:5566:7788:9900:aabb:ccdd:eeff]:1234");
    BOOST_CHECK(nodes.back()->IsInboundConn());
    BOOST_CHECK_EQUAL(nodes.back()->ConnectedThroughNetwork(), Network::NET_CJDNS);

    BOOST_TEST_MESSAGE("Call AddNode() for all the peers");
    for (auto node : connman->TestNodes()) {
        BOOST_CHECK(connman->AddNode({/*m_added_node=*/node->addr.ToStringAddrPort(), /*m_use_v2transport=*/true}));
        BOOST_TEST_MESSAGE(strprintf("peer id=%s addr=%s", node->GetId(), node->addr.ToStringAddrPort()));
    }

    BOOST_TEST_MESSAGE("\nCall AddNode() with 2 addrs resolving to existing localhost addnode entry; neither should be added");
    BOOST_CHECK(!connman->AddNode({/*m_added_node=*/"127.0.0.1", /*m_use_v2transport=*/true}));
    // OpenBSD doesn't support the IPv4 shorthand notation with omitted zero-bytes.
#if !defined(__OpenBSD__)
    BOOST_CHECK(!connman->AddNode({/*m_added_node=*/"127.1", /*m_use_v2transport=*/true}));
#endif

    BOOST_TEST_MESSAGE("\nExpect GetAddedNodeInfo to return expected number of peers with `include_connected` true/false");
    BOOST_CHECK_EQUAL(connman->GetAddedNodeInfo(/*include_connected=*/true).size(), nodes.size());
    BOOST_CHECK(connman->GetAddedNodeInfo(/*include_connected=*/false).empty());

    // Test AddedNodesContain()
    for (auto node : connman->TestNodes()) {
        BOOST_CHECK(connman->AddedNodesContain(node->addr));
    }
    AddPeer(id, nodes, *peerman, *connman, ConnectionType::OUTBOUND_FULL_RELAY);
    BOOST_CHECK(!connman->AddedNodesContain(nodes.back()->addr));

    BOOST_TEST_MESSAGE("\nPrint GetAddedNodeInfo contents:");
    for (const auto& info : connman->GetAddedNodeInfo(/*include_connected=*/true)) {
        BOOST_TEST_MESSAGE(strprintf("\nadded node: %s", info.m_params.m_added_node));
        BOOST_TEST_MESSAGE(strprintf("connected: %s", info.fConnected));
        if (info.fConnected) {
            BOOST_TEST_MESSAGE(strprintf("IP address: %s", info.resolvedAddress.ToStringAddrPort()));
            BOOST_TEST_MESSAGE(strprintf("direction: %s", info.fInbound ? "inbound" : "outbound"));
        }
    }

    BOOST_TEST_MESSAGE("\nCheck that all connected peers are correctly detected as connected");
    for (const auto& node : connman->TestNodes()) {
        BOOST_CHECK(connman->AlreadyConnectedToAddressPublic(node->addr));
    }

    // Clean up
    for (auto node : connman->TestNodes()) {
        peerman->FinalizeNode(*node);
    }
    connman->ClearTestNodes();
}

BOOST_FIXTURE_TEST_CASE(accepted_connection_handoff, PeerTest)
{
    auto connman = std::make_unique<ConnmanTestMsg>(0x1337, 0x1337, *m_node.addrman, *m_node.netgroupman, Params());
    auto peerman = PeerManager::make(*connman, *m_node.addrman, nullptr, *m_node.chainman, *m_node.mempool, *m_node.warnings, {});
    // Ensure connman finalizes and deletes nodes while peerman is still alive, even on early test failure.
    struct StopNodesGuard {
        ConnmanTestMsg& m_connman;
        ~StopNodesGuard() { m_connman.StopNodes(); }
    } stop_nodes_guard{*connman};

    // Use more inbound slots than SelectNodeToEvict() protects so an eviction candidate exists.
    constexpr size_t inbound_slots{40};
    CConnman::Options options;
    options.m_max_automatic_connections = inbound_slots + MAX_OUTBOUND_FULL_RELAY_CONNECTIONS + MAX_BLOCK_RELAY_ONLY_CONNECTIONS + MAX_FEELER_CONNECTIONS;
    options.m_msgproc = peerman.get();
    connman->Init(options);

    for (size_t i{0}; i < inbound_slots; ++i) {
        connman->CreateNodeFromAcceptedSocketPublic(std::make_unique<DynSock>(std::make_shared<DynSock::Pipes>()),
                                                    NetPermissionFlags::None,
                                                    CAddress{},
                                                    CAddress{ip(htonl(0x01010001 + static_cast<uint32_t>(i))), NODE_NONE});
    }
    BOOST_CHECK_EQUAL(connman->GetNodeCount(ConnectionDirection::In), inbound_slots);

    // Handing off connections from a background thread is backpressured until
    // SocketHandler() drains the slot, and DisconnectNodes() keeps m_nodes bounded.
    // Give each burst peer its own routable /16 netgroup so eviction always
    // targets the initial 1.1.0.0/16 group and every handed-off peer stays admitted.
    constexpr int num_burst{4};
    std::vector<std::shared_ptr<DynSock::Pipes>> burst_pipes;
    std::vector<std::weak_ptr<DynSock::Pipes>> burst_pipes_weak;
    std::vector<CService> burst_addrs;
    burst_pipes.reserve(num_burst);
    burst_pipes_weak.reserve(num_burst);
    burst_addrs.reserve(num_burst);
    for (int i{0}; i < num_burst; ++i) {
        auto pipes = std::make_shared<DynSock::Pipes>();
        burst_pipes_weak.emplace_back(pipes);
        burst_pipes.emplace_back(std::move(pipes));
        burst_addrs.emplace_back(ip(htonl(0x02010001 + (static_cast<uint32_t>(i) << 24))));
    }
    std::atomic<int> pushed{0};
    std::thread producer([&] {
        for (int i{0}; i < num_burst; ++i) {
            connman->PushAcceptedConnectionPublic(std::make_unique<DynSock>(std::move(burst_pipes[i])),
                                                  CAddress{},
                                                  CAddress{burst_addrs[i], NODE_NONE});
            ++pushed;
        }
    });

    const auto burst_deadline{std::chrono::steady_clock::now() + std::chrono::seconds{60}};
    while (pushed.load() < num_burst && std::chrono::steady_clock::now() < burst_deadline) {
        connman->DisconnectNodesPublic();
        BOOST_CHECK_LE(connman->GetNodeCount(ConnectionDirection::In), inbound_slots);
        connman->SocketHandlerPublic();
        BOOST_CHECK_LE(connman->GetNodeCount(ConnectionDirection::In), inbound_slots + 1);
    }
    const bool burst_completed{pushed.load() == num_burst};
    if (!burst_completed) {
        connman->Interrupt();
    }
    producer.join();
    BOOST_REQUIRE(burst_completed);
    // Drain the last slot entry and reap any evicted peer.
    connman->DisconnectNodesPublic();
    connman->SocketHandlerPublic();
    connman->DisconnectNodesPublic();
    BOOST_CHECK_EQUAL(connman->GetNodeCount(ConnectionDirection::In), inbound_slots);
    const auto nodes_after_burst{connman->TestNodes()};
    for (int i{0}; i < num_burst; ++i) {
        BOOST_CHECK(!burst_pipes_weak[i].expired());
        BOOST_CHECK(std::ranges::any_of(nodes_after_burst, [&](const CNode* node) { return node->addr == burst_addrs[i]; }));
    }

    // Peers already marked fDisconnect are not counted as occupying an inbound slot.
    CNode* disconnecting_peer{nodes_after_burst.back()};
    const NodeId disconnecting_id{disconnecting_peer->GetId()};
    std::vector<NodeId> active_ids;
    for (const CNode* node : nodes_after_burst) {
        if (node->GetId() != disconnecting_id) {
            active_ids.push_back(node->GetId());
        }
    }
    disconnecting_peer->fDisconnect = true;

    const CService replacement_addr{ip(htonl(0x06010001))};
    connman->CreateNodeFromAcceptedSocketPublic(std::make_unique<DynSock>(std::make_shared<DynSock::Pipes>()),
                                                NetPermissionFlags::None,
                                                CAddress{},
                                                CAddress{replacement_addr, NODE_NONE});
    const auto nodes_after_replace{connman->TestNodes()};
    BOOST_CHECK_EQUAL(nodes_after_replace.size(), inbound_slots + 1);
    BOOST_CHECK(std::ranges::any_of(nodes_after_replace, [&](const CNode* node) { return node->addr == replacement_addr; }));
    for (const NodeId id : active_ids) {
        const auto it{std::ranges::find_if(nodes_after_replace, [&](const CNode* node) { return node->GetId() == id; })};
        BOOST_REQUIRE(it != nodes_after_replace.end());
        BOOST_CHECK(!(*it)->fDisconnect);
    }
    connman->DisconnectNodesPublic();
    BOOST_CHECK_EQUAL(connman->GetNodeCount(ConnectionDirection::In), inbound_slots);

    // Interrupt() unblocks a producer waiting on a full handoff slot without
    // overwriting the pending connection.
    auto first_pipes = std::make_shared<DynSock::Pipes>();
    std::weak_ptr<DynSock::Pipes> first_pipes_weak{first_pipes};
    connman->PushAcceptedConnectionPublic(std::make_unique<DynSock>(std::move(first_pipes)),
                                          CAddress{},
                                          CAddress{ip(htonl(0x07010001)), NODE_NONE});
    auto second_pipes = std::make_shared<DynSock::Pipes>();
    std::weak_ptr<DynSock::Pipes> second_pipes_weak{second_pipes};
    std::promise<void> producer_started;
    auto started_future{producer_started.get_future()};
    std::promise<void> producer_done;
    auto producer_future{producer_done.get_future()};
    std::thread blocked_producer([&] {
        producer_started.set_value();
        connman->PushAcceptedConnectionPublic(std::make_unique<DynSock>(std::move(second_pipes)),
                                              CAddress{},
                                              CAddress{ip(htonl(0x08010001)), NODE_NONE});
        producer_done.set_value();
    });
    started_future.wait();
    connman->Interrupt();
    const bool woke_in_time{producer_future.wait_for(std::chrono::seconds{60}) == std::future_status::ready};
    if (!woke_in_time) {
        // Drain the slot so blocked_producer can exit cleanly on test failure.
        connman->SocketHandlerPublic();
    }
    blocked_producer.join();
    BOOST_CHECK(woke_in_time);
    BOOST_CHECK(!first_pipes_weak.expired());
    BOOST_CHECK(second_pipes_weak.expired());
}

BOOST_AUTO_TEST_SUITE_END()
