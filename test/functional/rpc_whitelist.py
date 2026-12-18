#!/usr/bin/env python3
# Copyright (c) 2017-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""
A test for RPC users with restricted permissions
"""
from test_framework.netutil import HTTPConnection
from test_framework.rpc_error_codes import RPC_INVALID_REQUEST
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    assert_equal,
    assert_raises_rpc_error,
    str_to_b64str,
)
import json
import urllib.parse

# Error codes from src/rpc/protocol.h
RPC_METHOD_NOT_PERMITTED = -38
RPC_REQUEST_NOT_EXECUTED = -39
NOT_EXECUTED = "Not executed because the batch includes methods the user is not permitted to call: "

def rpcpost(node, user, body):
    url = urllib.parse.urlparse(node.url)
    headers = {"Authorization": "Basic " + str_to_b64str('{}:{}'.format(user[0], user[3]))}
    conn = HTTPConnection(url.hostname, url.port, timeout=node.rpc_timeout)
    conn.connect()
    conn.request('POST', '/', body, headers)
    resp = conn.getresponse()
    # Read the body before closing the connection so callers can inspect it.
    resp.body = resp.read()
    conn.close()
    return resp


def rpccall(node, user, method, *, batch=False):
    request = {"method": method}
    return rpcpost(node, user, json.dumps([request] if batch else request))


def rpccall_v2(node, user, method, *, notification=False):
    request = {"jsonrpc": "2.0", "method": method}
    if not notification:
        request["id"] = 1
    return rpcpost(node, user, json.dumps(request))


def rpcbatch(node, user, methods):
    batch = [{"method": method, "id": i, "jsonrpc": "2.0"} for i, method in enumerate(methods)]
    return rpcpost(node, user, json.dumps(batch))


def parse_response(resp):
    """Return the HTTP status of a response and its body parsed as JSON, or None if the body is empty."""
    return resp.status, json.loads(resp.body) if resp.body else None


def get_permissions(whitelist):
    return [perm for perm in whitelist.split(",") if perm]


class RPCWhitelistTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        # Use a wallet if one is compiled, for the bitcoin-cli -generate check.
        self.uses_wallet = None

    def run_test(self):
        # 0 => Username
        # 1 => Password (Hashed)
        # 2 => Permissions
        # 3 => Password Plaintext
        self.users = [
            ["user1", "50358aa884c841648e0700b073c32b2e$b73e95fff0748cc0b517859d2ca47d9bac1aa78231f3e48fa9222b612bd2083e", "getbestblockhash,getblockcount,", "12345"],
            ["user2", "8650ba41296f62092377a38547f361de$4620db7ba063ef4e2f7249853e9f3c5c3592a9619a759e3e6f1c63f2e22f1d21", "getblockcount", "54321"]
        ]
        # For exceptions
        self.strange_users = [
            # Test empty
            ["strangedude", "62d67dffec03836edd698314f1b2be62$c2fb4be29bb0e3646298661123cf2d8629640979cabc268ef05ea613ab54068d", ":", "s7R4nG3R7H1nGZ"],
            ["strangedude2", "575c012c7fe4b1e83b9d809412da3ef7$09f448d0acfc19924dd62ecb96004d3c2d4b91f471030dfe43c6ea64a8f658c1", "", "s7R4nG3R7H1nGZ"],
            # Test trailing comma
            ["strangedude3", "23189c561b5975a56f4cf94030495d61$3a2f6aac26351e2257428550a553c4c1979594e36675bbd3db692442387728c0", ":getblockcount,", "s7R4nG3R7H1nGZ"],
            # Test overwrite
            ["strangedude4", "990c895760a70df83949e8278665e19a$8f0906f20431ff24cb9e7f5b5041e4943bdf2a5c02a19ef4960dcf45e72cde1c", ":getblockcount, getbestblockhash", "s7R4nG3R7H1nGZ"],
            ["strangedude4", "990c895760a70df83949e8278665e19a$8f0906f20431ff24cb9e7f5b5041e4943bdf2a5c02a19ef4960dcf45e72cde1c", ":getblockcount", "s7R4nG3R7H1nGZ"],
            # Testing the same permission twice
            ["strangedude5", "d12c6e962d47a454f962eb41225e6ec8$2dd39635b155536d3c1a2e95d05feff87d5ba55f2d5ff975e6e997a836b717c9", ":getblockcount,getblockcount", "s7R4nG3R7H1nGZ"],
            # Test non-whitelisted user
            ["strangedude6", "67e5583538958883291f6917883eca64$8a866953ef9c5b7d078a62c64754a4eb74f47c2c17821eb4237021d7ef44f991", None, "N4SziYbHmhC1"]
        ]
        # May call the node methods bitcoin-cli -getinfo uses but not the wallet
        # ones, one method that changes state, and the first of the two methods
        # bitcoin-cli -generate calls.
        self.batch_user = ["batchuser", "35f04be82e1e20a1d4a248763828a98e$9198bf9c68f21382fd5eb80726b80432e4149f84abf8e2b8ebf3de71f554f15e", "getnetworkinfo,getblockchaininfo,setnetworkactive,getnewaddress", "g3tInf0"]
        # These commands shouldn't be allowed for any user to test failures
        self.never_allowed = ["getnetworkinfo"]
        with open(self.nodes[0].datadir_path / "bitcoin.conf", "a") as f:
            f.write("\nrpcwhitelistdefault=0\n")
            for user in self.users + [self.batch_user]:
                f.write("rpcauth=" + user[0] + ":" + user[1] + "\n")
                f.write("rpcwhitelist=" + user[0] + ":" + user[2] + "\n")
            # Special cases
            for strangedude in self.strange_users:
                f.write("rpcauth=" + strangedude[0] + ":" + strangedude[1] + "\n")
                if strangedude[2] is not None:
                    f.write("rpcwhitelist=" + strangedude[0] + strangedude[2] + "\n")
        self.restart_node(0)

        for user in self.users:
            for permission in self.never_allowed:
                self.log.info(f"[{user[0]}]: Testing a non permitted permission ({permission})")
                assert_equal(403, rpccall(self.nodes[0], user, permission).status)
        # Now test the strange users
        for permission in self.never_allowed:
            self.log.info("Strange test 1")
            assert_equal(403, rpccall(self.nodes[0], self.strange_users[0], permission).status)
        for permission in self.never_allowed:
            self.log.info("Strange test 2")
            assert_equal(403, rpccall(self.nodes[0], self.strange_users[1], permission).status)
        self.log.info("Strange test 3")
        assert_equal(200, rpccall(self.nodes[0], self.strange_users[2], "getblockcount").status)
        self.log.info("Strange test 4")
        assert_equal(403, rpccall(self.nodes[0], self.strange_users[3], "getbestblockhash").status)
        self.log.info("Strange test 5")
        assert_equal(200, rpccall(self.nodes[0], self.strange_users[4], "getblockcount").status)

        self.test_denied_requests()
        self.test_denied_batches()

        self.test_users_permissions()
        self.test_rpcwhitelistdefault_permissions(0, 200)
        self.test_rejected_method_logging()

        # Replace file configurations
        self.nodes[0].replace_in_config([("rpcwhitelistdefault=0", "rpcwhitelistdefault=1")])
        with open(self.nodes[0].datadir_path / "bitcoin.conf", 'a') as f:
            f.write("rpcwhitelist=__cookie__:getblockcount,getblockchaininfo,getmempoolinfo,getindexinfo,getnetworkinfo,stop\n")
        self.restart_node(0)

        self.test_users_permissions()
        self.test_rpcwhitelistdefault_permissions(1, 403)

        # Ensure that not specifying -rpcwhitelistdefault is the same as
        # specifying -rpcwhitelistdefault=1. Only explicitly whitelisted users
        # should be allowed.
        self.nodes[0].replace_in_config([("rpcwhitelistdefault=1", "")])
        self.restart_node(0)
        self.test_users_permissions()
        self.test_rpcwhitelistdefault_permissions(1, 403)

    def test_denied_requests(self):
        """Replies to single requests for a method the user may not call."""
        self.log.info("A denied request")
        assert_equal(parse_response(rpccall(self.nodes[0], self.users[0], "getblockchaininfo")),
                     (403, {"result": None, "error": {"code": RPC_METHOD_NOT_PERMITTED, "message": "User is not permitted to call method 'getblockchaininfo'"}}))

        self.log.info("A denied JSON-RPC 2.0 request")
        assert_equal(parse_response(rpccall_v2(self.nodes[0], self.users[0], "getblockchaininfo")),
                     (200, {"jsonrpc": "2.0", "error": {"code": RPC_METHOD_NOT_PERMITTED, "message": "User is not permitted to call method 'getblockchaininfo'"}, "id": 1}))

        self.log.info("A denied JSON-RPC 2.0 notification")
        assert_equal(parse_response(rpccall_v2(self.nodes[0], self.users[0], "getblockchaininfo", notification=True)), (204, None))

        self.log.info("bitcoin-cli reports a denied request")
        cli = self.nodes[0].cli(f"-rpcuser={self.users[0][0]}", f"-rpcpassword={self.users[0][3]}")
        assert_raises_rpc_error(RPC_METHOD_NOT_PERMITTED, "User is not permitted to call method 'getblockchaininfo'", cli.getblockchaininfo)

        if self.is_wallet_compiled():
            self.log.info("bitcoin-cli -generate reports a denied generatetoaddress call")
            self.nodes[0].createwallet("generate")
            cli = self.nodes[0].cli(f"-rpcuser={self.batch_user[0]}", f"-rpcpassword={self.batch_user[3]}")
            assert_raises_rpc_error(RPC_METHOD_NOT_PERMITTED, "User is not permitted to call method 'generatetoaddress'", cli("-generate").send_cli)
            self.nodes[0].unloadwallet("generate")

    def test_denied_batches(self):
        """Replies to batches that include a method the user may not call."""
        self.log.info("A batch including a denied request")
        # user1 may call getblockcount but not getblockchaininfo or getnetworkinfo.
        not_executed = {"code": RPC_REQUEST_NOT_EXECUTED, "message": NOT_EXECUTED + "'getblockchaininfo', 'getnetworkinfo'"}
        # Only the first denial is logged.
        with self.nodes[0].assert_debug_log(expected_msgs=["not allowed to call method getblockchaininfo"],
                                            unexpected_msgs=["not allowed to call method getnetworkinfo"]):
            resp = rpcbatch(self.nodes[0], self.users[0], ["getblockcount", "getblockchaininfo", "getblockcount", "getnetworkinfo"])
        assert_equal(parse_response(resp),
                     (200, [{"jsonrpc": "2.0", "error": not_executed, "id": 0},
                            {"jsonrpc": "2.0", "error": {"code": RPC_METHOD_NOT_PERMITTED, "message": "User is not permitted to call method 'getblockchaininfo'"}, "id": 1},
                            {"jsonrpc": "2.0", "error": not_executed, "id": 2},
                            {"jsonrpc": "2.0", "error": {"code": RPC_METHOD_NOT_PERMITTED, "message": "User is not permitted to call method 'getnetworkinfo'"}, "id": 3}]))

        self.log.info("The held-back requests' error names only a few short denied methods")
        # Listing every denied method in every held-back request's error would
        # let the reply grow with the product of denied and held-back requests.
        resp = rpcbatch(self.nodes[0], self.users[0],
                        ["getblockcount", "x" * 65, "getblockchaininfo", "getnetworkinfo", "getblockchaininfo", "getmempoolinfo", "uptime"])
        assert_equal(parse_response(resp)[1][0]["error"],
                     {"code": RPC_REQUEST_NOT_EXECUTED, "message": NOT_EXECUTED + "'getblockchaininfo', 'getnetworkinfo', 'getmempoolinfo' and 2 more"})
        resp = rpcbatch(self.nodes[0], self.users[0], ["getblockcount", "x" * 65])
        assert_equal(parse_response(resp)[1][0]["error"], {"code": RPC_REQUEST_NOT_EXECUTED, "message": NOT_EXECUTED + "1 method with a long name"})

        self.log.info("Denied method names are quoted, so an empty one is visible")
        # Use user2, because user1's whitelist ends in a comma, which permits
        # the empty method name.
        resp = rpcbatch(self.nodes[0], self.users[1], ["getblockcount", ""])
        assert_equal(parse_response(resp)[1][0]["error"], {"code": RPC_REQUEST_NOT_EXECUTED, "message": NOT_EXECUTED + "''"})
        assert_equal(parse_response(resp)[1][1]["error"], {"code": RPC_METHOD_NOT_PERMITTED, "message": "User is not permitted to call method ''"})

        self.log.info("bitcoin-cli -getinfo, which sends a batch, reports a denied request")
        cli = self.nodes[0].cli(f"-rpcuser={self.users[0][0]}", f"-rpcpassword={self.users[0][3]}")
        assert_raises_rpc_error(RPC_METHOD_NOT_PERMITTED, "User is not permitted to call method 'getnetworkinfo'", cli("-getinfo").send_cli)

        self.log.info("bitcoin-cli -getinfo reports a denied request when the first request is permitted")
        cli = self.nodes[0].cli(f"-rpcuser={self.batch_user[0]}", f"-rpcpassword={self.batch_user[3]}")
        assert_raises_rpc_error(RPC_REQUEST_NOT_EXECUTED, NOT_EXECUTED + "'getwalletinfo', 'getbalances'", cli("-getinfo").send_cli)

        self.log.info("A batch including a denied request has no effect")
        resp = rpcpost(self.nodes[0], self.batch_user,
                       '[{"method": "setnetworkactive", "params": [false], "id": 0}, {"method": "getbestblockhash", "id": 1}]')
        assert_equal(parse_response(resp), (200, [{"result": None, "error": {"code": RPC_REQUEST_NOT_EXECUTED, "message": NOT_EXECUTED + "'getbestblockhash'"}, "id": 0},
                                                  {"result": None, "error": {"code": RPC_METHOD_NOT_PERMITTED, "message": "User is not permitted to call method 'getbestblockhash'"}, "id": 1}]))
        assert_equal(True, self.nodes[0].getnetworkinfo()["networkactive"])

        self.log.info("A denied notification refuses the batch, and gets no reply")
        resp = rpcpost(self.nodes[0], self.batch_user,
                       '[{"jsonrpc": "2.0", "method": "setnetworkactive", "params": [false], "id": 0}, {"jsonrpc": "2.0", "method": "getbestblockhash"}]')
        assert_equal(parse_response(resp), (200, [{"jsonrpc": "2.0", "error": {"code": RPC_REQUEST_NOT_EXECUTED, "message": NOT_EXECUTED + "'getbestblockhash'"}, "id": 0}]))
        assert_equal(True, self.nodes[0].getnetworkinfo()["networkactive"])

        self.log.info("A refused batch of only notifications gets HTTP 204 and no body")
        resp = rpcpost(self.nodes[0], self.batch_user,
                       '[{"jsonrpc": "2.0", "method": "setnetworkactive", "params": [false]}, {"jsonrpc": "2.0", "method": "getbestblockhash"}]')
        assert_equal(parse_response(resp), (204, None))
        assert_equal(True, self.nodes[0].getnetworkinfo()["networkactive"])

        self.log.info("A batch with a request missing its method, and a denied request")
        resp = rpcpost(self.nodes[0], self.users[0], '[{"id": 0}, {"method": "getnetworkinfo", "id": 1}]')
        assert_equal(parse_response(resp), (200, [{"result": None, "error": {"code": RPC_INVALID_REQUEST, "message": "Missing method"}, "id": 0},
                                                  {"result": None, "error": {"code": RPC_METHOD_NOT_PERMITTED, "message": "User is not permitted to call method 'getnetworkinfo'"}, "id": 1}]))

        self.log.info("A batch with a denied request that is also malformed")
        resp = rpcpost(self.nodes[0], self.users[0], '[{"jsonrpc": "3.0", "method": "getnetworkinfo", "id": 0}, {"method": "getblockcount", "id": 1}]')
        # It refuses the batch, but gets its parse error rather than -38.
        assert_equal(parse_response(resp), (200, [{"result": None, "error": {"code": RPC_INVALID_REQUEST, "message": "JSON-RPC version not supported"}, "id": 0},
                                                  {"result": None, "error": {"code": RPC_REQUEST_NOT_EXECUTED, "message": NOT_EXECUTED + "'getnetworkinfo'"}, "id": 1}]))

        self.log.info("A batch with a request missing its method")
        resp = rpcpost(self.nodes[0], self.users[0], '[{"method": "getblockcount", "id": 0}, {"id": 1}]')
        assert_equal(parse_response(resp), (200, [{"result": self.nodes[0].getblockcount(), "error": None, "id": 0},
                                                  {"result": None, "error": {"code": RPC_INVALID_REQUEST, "message": "Missing method"}, "id": 1}]))

        self.log.info("A batch with a request that is not an object")
        resp = rpcpost(self.nodes[0], self.users[0], '[{"method": "getblockcount", "id": 0}, "not an object"]')
        assert_equal(parse_response(resp), (200, [{"result": self.nodes[0].getblockcount(), "error": None, "id": 0},
                                                  {"result": None, "error": {"code": RPC_INVALID_REQUEST, "message": "Invalid Request object"}, "id": None}]))

    def test_rejected_method_logging(self):
        """Test logging a method rejected by the RPC whitelist."""
        self.log.info(f"[{self.users[0][0]}]: Testing rejected method logging")
        forged_log_line = "ERROR: ConnectTip: ConnectBlock 0000000000000000deadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeef failed, bad-txns-inputs-missingorspent"
        # Stripping special characters could make the log appear to reject a whitelisted method
        for rejected_method in [f"getblock\n{forged_log_line}", 'getblock!"#$%&\'*+<=>[\\]^`{|}~']:
            for batch in [False, True]:
                with self.nodes[0].assert_debug_log([f"not allowed to call method {rejected_method}".replace("\n", "\\x0a")]):
                    # A refused batch gets HTTP 200, like any other batch.
                    assert_equal(200 if batch else 403, rpccall(self.nodes[0], self.users[0], rejected_method, batch=batch).status)

    def test_users_permissions(self):
        """
        * Permissions:
            (user1): getbestblockhash,getblockcount
            (user2): getblockcount
        Expected result:  * users can only access whitelisted methods
        """
        for user in self.users:
            permissions = get_permissions(user[2])
            for permission in permissions:
                self.log.info(f"[{user[0]}]: Testing whitelisted user permission ({permission})")
                assert_equal(200, rpccall(self.nodes[0], user, permission).status)
            self.log.info(f"[{user[0]}]: Testing non-permitted permission: getblockchaininfo")
            assert_equal(403, rpccall(self.nodes[0], user, "getblockchaininfo").status)

    def test_rpcwhitelistdefault_permissions(self, default_value, expected_status):
        """
        * rpcwhitelistdefault={default_value}
        * No Permissions defined
        Expected result: strangedude6 (not whitelisted) access is determined by default_value
        When default_value=0: expects 200
        When default_value=1: expects 403
        """
        user = self.strange_users[6]  # strangedude6
        for permission in ["getbestblockhash", "getblockchaininfo"]:
            self.log.info(f"[{user[0]}]: Testing rpcwhitelistdefault={default_value} no specified permission ({permission})")
            assert_equal(expected_status, rpccall(self.nodes[0], user, permission).status)
            resp = rpccall_v2(self.nodes[0], user, permission)
            assert_equal(200, resp.status)
            if default_value:
                assert_equal(RPC_METHOD_NOT_PERMITTED, json.loads(resp.body)["error"]["code"])
        if default_value:
            self.log.info(f"[{user[0]}]: Testing rpcwhitelistdefault={default_value} batch")
            # Every request is refused, none runs, and the notification gets no reply.
            resp = rpcpost(self.nodes[0], user, '[{"jsonrpc": "2.0", "method": "setnetworkactive", "params": [false], "id": 0}, '
                                                '{"jsonrpc": "2.0", "method": "getbestblockhash", "id": 1}, '
                                                '{"jsonrpc": "2.0", "method": "getblockcount"}]')
            denied = {"code": RPC_METHOD_NOT_PERMITTED, "message": "User is not permitted to call any methods"}
            assert_equal(parse_response(resp), (200, [{"jsonrpc": "2.0", "error": denied, "id": 0},
                                                      {"jsonrpc": "2.0", "error": denied, "id": 1}]))
            assert_equal(True, self.nodes[0].getnetworkinfo()["networkactive"])
        # An empty batch has nothing to refuse.
        assert_equal(parse_response(rpcpost(self.nodes[0], user, "[]")), (200, []))


if __name__ == "__main__":
    RPCWhitelistTest(__file__).main()
