#!/usr/bin/env python3
# Copyright (c) The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test the HTTP server basics."""

from test_framework.test_framework import BitcoinTestFramework
from test_framework.netutil import HTTPConnection, NETWORK_ERRORS
from test_framework.util import (
    assert_equal,
    assert_greater_than_or_equal,
    assert_raises,
    mine_large_block,
    str_to_b64str,
)
from test_framework.wallet import MiniWallet

import concurrent.futures
import http.client
import re
import socket
import threading
import time
import urllib.parse

# Configuration option for some tests
RPCSERVERTIMEOUT = 2
# Set in httpserver.h
MAX_HEADERS_SIZE = 8192
MAX_BODY_SIZE = 32 * 1024 * 1024


class BitcoinHTTPConnection:
    def __init__(self, node):
        self.url = urllib.parse.urlparse(node.url)
        self.timeout = node.rpc_timeout
        self.authpair = f'{self.url.username}:{self.url.password}'
        self.headers = {"Authorization": f"Basic {str_to_b64str(self.authpair)}"}
        self.reset_conn()

    def reset_conn(self):
        self.conn = HTTPConnection(self.url.hostname, self.url.port, timeout=self.timeout)
        self.conn.connect()

    def sock_closed(self):
        if self.conn.sock is None:
            return True
        try:
            self.conn.request('GET', '/')
            self.conn.getresponse().read()
            return False
        except NETWORK_ERRORS:
            return True

    def close_sock(self):
        self.conn.close()

    def set_timeout(self, seconds):
        self.conn.sock.settimeout(seconds)

    def add_header(self, key, value):
        self.headers.update({key: value})

    def _request(self, method, path, data, connection_header, **kwargs):
        headers = self.headers.copy()
        if connection_header is not None:
            headers["Connection"] = connection_header
        self.conn.request(method, path, data, headers, **kwargs)
        return self.conn.getresponse()

    def post(self, path, data, connection_header=None, **kwargs):
        return self._request('POST', path, data, connection_header, **kwargs)

    def get(self, path, connection_header=None):
        return self._request('GET', path, '', connection_header)

    def send_raw(self, data):
        self.conn.sock.sendall(data)

    def post_raw(self, path, data):
        data_bytes = data.encode("utf-8")
        req = f"POST {path} HTTP/1.1\r\n"
        req += f'Authorization: Basic {str_to_b64str(self.authpair)}\r\n'
        req += f'Content-Length: {len(data_bytes)}\r\n\r\n'
        self.send_raw(req.encode("ascii") + data_bytes)

    def recv_raw(self):
        '''
        Blocking socket will wait until data is received and return up to 1024 bytes
        '''
        return self.conn.sock.recv(1024)

    def expect_timeout(self, seconds):
        # Wait for response, but expect a timeout disconnection
        start = time.monotonic()
        response1 = self.recv_raw()
        duration = time.monotonic() - start
        # Server disconnected with EOF
        assert_equal(response1, b"")
        # Server did not disconnect before the configured idle duration
        # (allowing 1s of jitter between client and server). There is no
        # upper bound: slow CI machines can overshoot arbitrarily, and the
        # socket timeout (rpc_timeout) already catches a server that never
        # disconnects. Exact timing is covered by httpserver_tests.
        assert duration >= seconds - 1, f"Server disconnected too fast: {duration} < {seconds}"
        # The connection is definitely closed.
        assert self.sock_closed()

class HTTPBasicsTest (BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1

    def setup_network(self):
        self.setup_nodes()
        self.node = self.nodes[0]

    def send_bad_and_tolerate_disconnect(self, conn, predicate_fn):
        '''
        Tolerate a race condition when sending a malformed request that should result
        in the server disconnecting the client. The server *should* be sending an error
        response as well but in some conditions on some platforms (Windows) the python
        client might encounter the socket error before processing the response.
        '''
        with self.node.assert_debug_log([f"HTTPResponse (status code: {http.client.BAD_REQUEST}"]):
            try:
                response = predicate_fn()
                assert_equal(response.status, http.client.BAD_REQUEST)
                self.log.info(f"Client received expected {http.client.BAD_REQUEST} response before connection was terminated")
                # Drain server response
                response.read()
                conn.set_timeout(2)
            except NETWORK_ERRORS:
                self.log.info(f"Client did not receive expected {http.client.BAD_REQUEST} response before connection was terminated")
        assert conn.sock_closed()


    def run_test(self):
        # The test framework typically reuses a single persistent HTTP connection
        # for all RPCs to a TestNode. Because we are setting -rpcservertimeout
        # so low on this one node, its connection will quickly timeout and get dropped by
        # the server. Negating this setting will force the AuthServiceProxy
        # for this node to create a fresh new HTTP connection for every command
        # called for the remainder of this test.
        self.node.reuse_http_connections = False

        self.check_default_connection()
        self.check_socket_exclusivity()
        self.check_keepalive_connection()
        self.check_close_connection()
        self.check_excessive_request_size()
        self.check_pipelining(with_invalid_second_request=False)
        self.check_pipelining(with_invalid_second_request=True)
        self.check_chunked_transfer()
        self.check_idle_timeout()
        self.check_trickled_request_timeout()
        self.check_server_busy_idle_timeout()
        self.check_auth_required()
        self.check_wrong_credentials()
        self.check_malformed_auth_headers()
        self.check_disallowed_http_methods()
        self.check_path_traversal()
        self.check_request_smuggling_cl_te()
        self.check_duplicate_content_length()
        self.check_null_byte_in_uri()
        self.check_invalid_http_version()
        self.check_whitespace_in_headers()
        self.check_connection_limit()
        self.check_connection_limit_idle_clients()
        self.check_connection_limit_close_on_reply()
        self.check_pipelined_data_is_throttled()
        self.check_slow_read_throttle()


    def check_default_connection(self):
        self.log.info("Checking default HTTP/1.1 connection persistence")
        conn = BitcoinHTTPConnection(self.node)
        # Make request without explicit "Connection" header
        response1 = conn.post('/', '{"method": "getbestblockhash"}').read()
        assert b'"error":null' in response1
        # Connection still open after request
        assert not conn.sock_closed()
        # Make second request without explicit "Connection" header
        response2 = conn.post('/', '{"method": "getchaintips"}').read()
        assert b'"error":null' in response2
        # Connection still open after second request
        assert not conn.sock_closed()
        # Close
        conn.close_sock()
        assert conn.sock_closed()


    def check_socket_exclusivity(self):
        self.log.info("Checking that another process cannot bind the HTTP listen port")
        url = urllib.parse.urlparse(self.node.url)
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as competing_listener:
            competing_listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            # Ill-configured sockets permit port reuse unless the original
            # listener requested exclusive address use.
            assert_raises(
                OSError,
                lambda: competing_listener.bind((url.hostname, url.port)))


    def check_keepalive_connection(self):
        self.log.info("Checking keep-alive connection persistence")
        conn = BitcoinHTTPConnection(self.node)
        # Make request with explicit "Connection: keep-alive" header
        response1 = conn.post('/', '{"method": "getbestblockhash"}', connection_header='keep-alive').read()
        assert b'"error":null' in response1
        # Connection still open after request
        assert not conn.sock_closed()
        # Make second request with explicit "Connection" header
        response2 = conn.post('/', '{"method": "getchaintips"}', connection_header='keep-alive').read()
        assert b'"error":null' in response2
        # Connection still open after second request
        assert not conn.sock_closed()
        # Close
        conn.close_sock()
        assert conn.sock_closed()


    def check_close_connection(self):
        self.log.info("Checking close connection after response")
        conn = BitcoinHTTPConnection(self.node)
        # Make request with explicit "Connection: close" header
        response1 = conn.post('/', '{"method": "getbestblockhash"}', connection_header='close').read()
        assert b'"error":null' in response1
        # Connection closed after response
        assert conn.sock_closed()


    def check_excessive_request_size(self):
        self.log.info("Checking excessive request size")

        # Large URI plus up to 1000 bytes of default headers
        # added by python's http.client still below total limit.
        conn = BitcoinHTTPConnection(self.node)
        response1 = conn.get(f'/{"x" * (MAX_HEADERS_SIZE - 1000)}')
        assert_equal(response1.status, http.client.NOT_FOUND)

        # Excessive URI size plus default headers breaks the limit.
        conn = BitcoinHTTPConnection(self.node)
        self.send_bad_and_tolerate_disconnect(conn, lambda: conn.get(f'/{"x" * MAX_HEADERS_SIZE}'))

        # Compute how many short header lines need to be added to http.client
        # default headers to make / break the total limit in a single request.
        header_line_length = len("header_0000: foo\r\n")
        headers_below_limit = (MAX_HEADERS_SIZE - 1000) // header_line_length
        headers_above_limit = MAX_HEADERS_SIZE // header_line_length

        # Many small header lines is ok
        conn = BitcoinHTTPConnection(self.node)
        for i in range(headers_below_limit):
            conn.add_header(f"header_{i:04}", "foo")
        response3 = conn.get('/x')
        assert_equal(response3.status, http.client.NOT_FOUND)

        # Too many small header lines exceeds total headers size allowed
        conn = BitcoinHTTPConnection(self.node)
        for i in range(headers_above_limit):
            conn.add_header(f"header_{i:04}", "foo")
        self.send_bad_and_tolerate_disconnect(conn, lambda: conn.get('/x'))

        # Compute how much data we can add to a request message body
        # to make / break the limit.
        base_request_body_size = len('{"jsonrpc": "2.0", "id": "0", "method": "submitblock", "params": [""]}}')
        bytes_below_limit = MAX_BODY_SIZE - base_request_body_size
        bytes_above_limit = MAX_BODY_SIZE - base_request_body_size + 2

        # Large request body size is ok
        conn = BitcoinHTTPConnection(self.node)
        response4 = conn.post('/', f'{{"jsonrpc": "2.0", "id": "0", "method": "submitblock", "params": ["{"0" * bytes_below_limit}"]}}')
        assert_equal(response4.status, http.client.OK)

        conn = BitcoinHTTPConnection(self.node)

        # Split off the send into a background thread. When the server detects
        # the excessive size it will stop reading from the socket, but the client
        # will continue trying to write until the backpressure eventually
        # drops the TCP window size to 0.

        def send_excessive_body(self, conn):
            try:
                # Excessive body size is invalid
                conn.post_raw('/', f'{{"jsonrpc": "2.0", "id": "0", "method": "submitblock", "params": ["{"0" * bytes_above_limit}"]}}')
                # On some platforms (e.g. Windows) the whole request may be
                # accepted into the OS send buffer before the server disconnects.
                # It's ok to allow that, the server-side behavior is asserted in
                # the socket-close check below.
                self.log.info("Client finished sending request before connection was terminated")
            except NETWORK_ERRORS:
                self.log.info("Client did not finish sending request before connection was terminated")

        with (
            self.node.assert_debug_log([f"HTTPResponse (status code: {http.client.REQUEST_ENTITY_TOO_LARGE}"]),
            concurrent.futures.ThreadPoolExecutor(max_workers=1) as executor,
        ):
            send_request = executor.submit(send_excessive_body, self, conn)
            send_request.result(timeout=5)
            self.wait_until(conn.sock_closed, timeout=5)


    def check_pipelining(self, with_invalid_second_request):
        """
        Requests are responded to in the order in which they were received
        See https://www.rfc-editor.org/rfc/rfc7230#section-6.3.2
        """
        self.log.info("Check pipelining" + (" with invalid second request" if with_invalid_second_request else ""))
        tip_height = self.node.getblockcount()
        conn = BitcoinHTTPConnection(self.node)
        conn.set_timeout(5)

        # Send two requests in a row.
        # The first request will block the second indefinitely
        conn.post_raw('/', f'{{"method": "waitforblockheight", "params": [{tip_height + 1}]}}')
        if with_invalid_second_request:
            conn.post_raw(f'/{"x" * MAX_HEADERS_SIZE * 2}', '{"method": "getblockcount"}')
        else:
            conn.post_raw('/', '{"method": "getblockcount"}')

        # The server should not respond to the second request until the first
        # request has been handled. Since the server will not respond at all
        # to the first request until we generate a block we expect a socket timeout.
        assert_raises(TimeoutError, lambda: conn.recv_raw())

        # Use a separate http connection to generate a block
        self.generate(self.node, 1, sync_fun=self.no_op)

        # Wait for responses to be received
        if with_invalid_second_request:
            OK = 1
            BAD = 1
        else:
            OK = 2
            BAD = 0
        res = b""
        while True:
            res += conn.recv_raw()
            if res.count(b"HTTP/1.1 200") == OK and res.count(b"HTTP/1.1 400") == BAD:
                break

        # waitforblockheight was responded to first, and then getblockcount
        # which includes the block added after the request was made
        chunks = res.split(b'"result":')
        assert chunks[1].startswith(b'{"hash":')
        if with_invalid_second_request:
            # The response to the in-flight first request is sent before the
            # error generated by parsing the second one, even though the second
            # request could have been rejected much earlier.
            assert res.index(b"HTTP/1.1 200") < res.index(b"HTTP/1.1 400")
        else:
            assert chunks[2].startswith(bytes(f'{tip_height + 1}', 'utf8'))


    def check_chunked_transfer(self):
        self.log.info("Check HTTP request encoded with chunked transfer")
        conn = BitcoinHTTPConnection(self.node)
        headers_chunked = conn.headers.copy()
        headers_chunked.update({"Transfer-encoding": "chunked"})
        body_chunked = [
            b'{"method": "submitblock", "params": ["',
            b'0' * 1000000,
            b'1' * 1000000,
            b'2' * 1000000,
            b'3' * 1000000,
            b'"]}'
        ]
        conn.conn.request(
            method='POST',
            url='/',
            body=iter(body_chunked),
            headers=headers_chunked,
            encode_chunked=True)
        response1 = conn.recv_raw()
        assert b'{"result":"high-hash","error":null}\n' in response1

        self.log.info("Check excessive size HTTP request encoded with chunked transfer")
        conn = BitcoinHTTPConnection(self.node)
        headers_chunked = conn.headers.copy()
        headers_chunked.update({"Transfer-encoding": "chunked"})
        body_chunked = [
            b'{"method": "submitblock", "params": ["',
            b'0' * 10000000,
            b'1' * 10000000,
            b'2' * 10000000,
            b'3' * 10000000,
            b'"]}'
        ]

        # Split off the send into a background thread. When the server detects
        # the excessive size it will stop reading from the socket, but the client
        # will continue trying to write until the backpressure eventually
        # drops the TCP window size to 0.

        def send_excessive_chunked(self, conn):
            try:
                conn.conn.request(
                    method='POST',
                    url='/',
                    body=iter(body_chunked),
                    headers=headers_chunked,
                    encode_chunked=True)
                # On some platforms (e.g. Windows) the whole request may be
                # accepted into the OS send buffer before the server disconnects.
                # It's ok to allow that, the server-side behavior is asserted in
                # the socket-close check below.
                self.log.info("Client finished sending request before connection was terminated")
            except NETWORK_ERRORS:
                self.log.info("Client did not finish sending request before connection was terminated")

        with (
            self.node.assert_debug_log([f"HTTPResponse (status code: {http.client.REQUEST_ENTITY_TOO_LARGE}"]),
            concurrent.futures.ThreadPoolExecutor(max_workers=1) as executor,
        ):
            send_request = executor.submit(send_excessive_chunked, self, conn)
            send_request.result(timeout=5)
            try:
                conn.conn.getresponse().read()  # Clear pending-request state before next probe.
            except NETWORK_ERRORS:
                pass
            self.wait_until(conn.sock_closed, timeout=5)


    def check_idle_timeout(self):
        self.log.info("Check -rpcservertimeout")

        # This is the amount of time the server will wait for a client to
        # send a complete request. Test it by sending an incomplete but
        # so-far otherwise well-formed HTTP request, and never finishing it.
        self.restart_node(0, extra_args=[f"-rpcservertimeout={RPCSERVERTIMEOUT}"])

        # Copied from http_incomplete_test_() in regress_http.c in libevent.
        # A complete request would have an additional "\r\n" at the end.
        bad_http_request = "GET /test1 HTTP/1.1\r\nHost: somehost\r\n"
        conn = BitcoinHTTPConnection(self.node)
        conn.send_raw(bad_http_request.encode("ascii"))

        conn.expect_timeout(RPCSERVERTIMEOUT)

        # Sanity check -- complete requests don't timeout waiting for completion
        good_http_request = "GET /test2 HTTP/1.1\r\nHost: somehost\r\n\r\n"
        conn.reset_conn()
        conn.send_raw(good_http_request.encode("ascii"))
        response = conn.recv_raw()
        assert response.startswith(b"HTTP/1.1 404 Not Found")

        # Still open
        assert not conn.sock_closed()


    def check_trickled_request_timeout(self):
        self.log.info("Check that -rpcservertimeout disconnects clients that never finish a request")

        # A client that keeps sending resets the idle timer with every byte, so
        # only the completion deadline can free its connection slot. Allow a
        # single connection, so that one such client fills the server.
        self.restart_node(0, extra_args=[f"-rpcservertimeout={RPCSERVERTIMEOUT}", "-rpcmaxconnections=1"])

        # Free the slot held by the framework's last RPC, as check_connection_limit()
        # does. The replacement doesn't open a socket until it has something to send.
        self.node._rpc = self.node.create_new_rpc_connection(mode="AUTHPROXY")

        # Take the only slot. Completing one request first makes sure the server
        # has accepted the connection before the unfinished request starts.
        conn = BitcoinHTTPConnection(self.node)
        conn.post('/', '{"method": "getblockcount"}').read()

        # A valid request, sent one byte at a time from a background thread.
        # At this pace it takes about an hour to send, so it never completes
        # during the test. The pace is too fast for the idle timeout, and the
        # first byte arms the server's deadline right away.
        slow_http_request = f'GET /{"x" * (MAX_HEADERS_SIZE - 1000)} HTTP/1.1\r\n\r\n'.encode("ascii")
        stop_trickling = threading.Event()

        def trickle_request(conn):
            for i in range(len(slow_http_request)):
                try:
                    conn.send_raw(slow_http_request[i:i + 1])
                except NETWORK_ERRORS:
                    # The server disconnected mid-write.
                    return "errors"
                if stop_trickling.wait(RPCSERVERTIMEOUT / 4):
                    return "stopped"
            return "completed"

        start = time.monotonic()
        with concurrent.futures.ThreadPoolExecutor(max_workers=1) as ex:
            future = ex.submit(trickle_request, conn)
            try:
                # The server is full, so a new client waits in the kernel's accept queue.
                # It only gets served if the trickling doesn't push the deadline back,
                # because the request takes far longer to send than the client waits.
                # There is no upper bound on the wait, as in expect_timeout(). The
                # socket's default timeout, rpc_timeout, catches a server that never
                # frees the slot. The log check keeps this from passing on an idle
                # timeout instead.
                waiting_conn = BitcoinHTTPConnection(self.node)
                with self.node.assert_debug_log(["took too long to send a complete request"]):
                    waiting_conn.post_raw('/', '{"method": "getblockcount"}')
                    response = waiting_conn.recv_raw()
                    duration = time.monotonic() - start
                    assert response.startswith(b"HTTP/1.1 200 OK")

                # The slot isn't freed before the deadline. `start` is taken before the
                # first byte goes out, so the server can't have waited longer than this.
                assert_greater_than_or_equal(duration, RPCSERVERTIMEOUT)
            finally:
                # Stop the trickling even if an assertion failed, so leaving the
                # executor doesn't wait for the whole request to be sent.
                stop_trickling.set()

            # The trickling client never got to finish its request.
            assert future.result(timeout=5) != "completed"

        # The server dropped the trickling client at the deadline.
        assert conn.sock_closed()

        # Close the waiting connection for clean up, so the next restart's stop
        # RPC doesn't wait for its idle timeout.
        waiting_conn.close_sock()


    def check_server_busy_idle_timeout(self):
        self.log.info("Check that -rpcservertimeout won't close on a delayed response")

        self.restart_node(0, extra_args=[f"-rpcservertimeout={RPCSERVERTIMEOUT}"])

        tip_height = self.node.getblockcount()
        conn = BitcoinHTTPConnection(self.node)
        conn.post_raw('/', f'{{"method": "waitforblockheight", "params": [{tip_height + 1}]}}')

        # Wait until after the timeout, then generate a block with a second HTTP connection
        time.sleep(RPCSERVERTIMEOUT + 1)
        generated_block = self.generate(self.node, 1, sync_fun=self.no_op)[0]

        # The first connection gets the response it is patiently waiting for
        response1 = conn.recv_raw().decode()
        assert generated_block in response1
        # The connection is still open
        assert not conn.sock_closed()

        # Now it will actually close due to idle timeout
        conn.expect_timeout(RPCSERVERTIMEOUT)


    def check_auth_required(self):
        self.log.info("Check that requests without credentials return 401 Unauthorized with WWW-Authenticate")
        conn = BitcoinHTTPConnection(self.node)
        conn.headers = {}
        response = conn.post('/', '{"method": "getbestblockhash"}')
        assert_equal(response.status, http.client.UNAUTHORIZED)
        assert response.getheader('WWW-Authenticate') is not None


    def check_wrong_credentials(self):
        self.log.info("Check that incorrect credentials return 401 Unauthorized")
        conn = BitcoinHTTPConnection(self.node)
        wrong_pair = f"{conn.url.username}:wrong_password"
        conn.headers = {"Authorization": f"Basic {str_to_b64str(wrong_pair)}"}
        response = conn.post('/', '{"method": "getbestblockhash"}')
        assert_equal(response.status, http.client.UNAUTHORIZED)
        assert response.getheader('WWW-Authenticate') is not None


    def check_malformed_auth_headers(self):
        self.log.info("Check that malformed Authorization headers return 401 Unauthorized")
        cases = [
            "Bearer sometoken123",
            'Digest username="user", realm="test"',
            "Basic !!!notbase64!!!",
            f"Basic {str_to_b64str('nocolon')}",
            "Basic ",
        ]
        for auth_value in cases:
            conn = BitcoinHTTPConnection(self.node)
            conn.headers = {"Authorization": f"{auth_value}"}
            response = conn.post('/', '{"method": "getbestblockhash"}')
            assert_equal(response.status, http.client.UNAUTHORIZED)
            assert response.getheader('WWW-Authenticate') is not None


    def check_disallowed_http_methods(self):
        self.log.info("Check that unsafe or unsupported HTTP methods are rejected")
        for method, err in [
            ['TRACE',   http.client.METHOD_NOT_ALLOWED],
            ['CONNECT', http.client.METHOD_NOT_ALLOWED],
            ['DELETE',  http.client.METHOD_NOT_ALLOWED],
            ['PATCH',   http.client.METHOD_NOT_ALLOWED],
            ['OPTIONS', http.client.METHOD_NOT_ALLOWED],
            ['GET',     http.client.METHOD_NOT_ALLOWED] # RPC endpoint '/' only handles POST
        ]:
            conn = BitcoinHTTPConnection(self.node)
            response = conn._request(method, '/', data=None, connection_header=None)
            assert_equal(response.status, err)


    def check_path_traversal(self):
        self.log.info("Check that path traversal attempts are safely rejected")
        traversal_paths = [
            '/../etc/passwd',
            '/../../etc/shadow',
            '/%2e%2e/%2e%2e/etc/passwd',     # URL-encoded dots
            '/..%2Fetc%2Fpasswd',            # URL-encoded slash
            '/.%2e/.%2e/etc/passwd',         # mixed encoding
            '/valid/../../../etc/passwd',
        ]
        for path in traversal_paths:
            conn = BitcoinHTTPConnection(self.node)
            response = conn.get(path)
            assert_equal(response.status, http.client.NOT_FOUND)


    def check_request_smuggling_cl_te(self):
        self.log.info("Check request smuggling is not possible")
        # https://www.rfc-editor.org/rfc/rfc7230#section-3.3.3
        # Transfer-Encoding takes precedence over Content-Length.
        # Sending both creates a smuggling vector: a front-end proxy that
        # uses Content-Length while the back-end uses Transfer-Encoding lets an
        # attacker prepend arbitrary bytes to the next victim's request.

        # The real JSON-RPC body sent as a single chunk.
        body = b'{"method":"getblockcount"}'
        # Content-Length is set to the length of just the chunk-size line
        # ("1a\r\n" = 4 bytes), not the full chunked body — the ambiguity that
        # smuggling exploits. A server using Transfer-Encoding reads the complete
        # chunk and responds with the block count; a server confused by the
        # mismatch may stall, close the connection, or return an error.
        chunk_size_line = f"{len(body):x}\r\n".encode("ascii")
        # Signals end of body
        empty_chunk = b'\r\n0\r\n\r\n'
        chunk_body = chunk_size_line + body + empty_chunk

        conn = BitcoinHTTPConnection(self.node)
        raw = (
            f"POST / HTTP/1.1\r\n"
            f"Host: {conn.url.hostname}\r\n"
            f"Authorization: Basic {str_to_b64str(conn.authpair)}\r\n"
            f"Content-Length: {len(chunk_size_line)}\r\n"
            f"Transfer-Encoding: chunked\r\n"
            f"\r\n"
        ).encode("ascii") + chunk_body
        conn.send_raw(raw)
        response = conn.recv_raw().decode()
        assert "HTTP/1.1 200 OK" in response
        count = self.node.getblockcount()
        assert f'"result":{count}' in response


    def check_duplicate_content_length(self):
        self.log.info("Check that duplicate Content-Length headers are handled")
        # https://www.rfc-editor.org/rfc/rfc7230#section-3.3.3
        # Multiple Content-Length headers with differing values "MUST"
        # result in an error.
        conn = BitcoinHTTPConnection(self.node)
        body = '{"method":"getblockcount"}'
        raw = (
            f"POST / HTTP/1.1\r\n"
            f"Host: {conn.url.hostname}\r\n"
            f"Authorization: Basic {str_to_b64str(conn.authpair)}\r\n"
            f"Content-Length: {len(body)}\r\n"
            f"Content-Length: 999\r\n"
            f"\r\n"
            f"{body}"
        ).encode("ascii")
        conn.send_raw(raw)
        response = conn.recv_raw().decode()
        assert response.startswith("HTTP/1.1 400")


    def check_null_byte_in_uri(self):
        self.log.info("Check that null bytes in the URI are safely rejected")
        # Null-byte injection can truncate the path string in C environments,
        # bypassing suffix/extension checks and causing unexpected file access.
        conn = BitcoinHTTPConnection(self.node)
        raw = (
            "GET /safe\x00/../etc/passwd HTTP/1.1\r\n"
            f"Host: {conn.url.hostname}\r\n"
            f"Authorization: Basic {str_to_b64str(conn.authpair)}\r\n"
            "\r\n"
        ).encode("ascii")
        conn.send_raw(raw)
        response = conn.recv_raw().decode()
        assert response.startswith("HTTP/1.1 400")


    def check_invalid_http_version(self):
        self.log.info("Check that requests with invalid HTTP versions are safely rejected")
        cases = [
            b"GET / \r\n\r\n",                                    # HTTP/0.9 — no version
            b"GET / HTTP/9.9\r\nHost: localhost\r\n\r\n",         # far-future version
            b"GET / HTTP/INVALID\r\nHost: localhost\r\n\r\n",     # non-numeric version
            b"GET / NOTHTTP/1.1\r\nHost: localhost\r\n\r\n",      # wrong protocol name
        ]
        for raw in cases:
            conn = BitcoinHTTPConnection(self.node)
            conn.send_raw(raw)
            response = conn.recv_raw().decode()
            assert response.startswith("HTTP/1.1 400")


    def check_whitespace_in_headers(self):
        self.log.info("Check that requests with whitespace in headers are rejected")
        # Extra whitespace before colon in header.
        conn = BitcoinHTTPConnection(self.node)
        conn.headers = {"Authorization ": f"Basic {str_to_b64str(conn.authpair)}"}
        self.send_bad_and_tolerate_disconnect(conn, lambda: conn.post('/', '{"method": "getbestblockhash"}'))

        # Extra whitespace at start of new line.
        # "line folding" as defined in
        # https://www.rfc-editor.org/rfc/rfc2616#section-2.2
        # is considered unsafe and is explicitly deprecated in
        # https://www.rfc-editor.org/rfc/rfc7230#section-3.2.4
        conn = BitcoinHTTPConnection(self.node)
        conn.headers = {"Authorization": f"Basic \n {str_to_b64str(conn.authpair)}"}
        self.send_bad_and_tolerate_disconnect(conn, lambda: conn.post('/', '{"method": "getbestblockhash"}'))


    def check_connection_limit(self):
        self.log.info("Check connection limits")

        # Disable timeout so the initial batch of clients stays connected
        # until the end of the test.
        for comment,                  extra_args,                                      limit in [
            ("default (16)",          ["-rpcservertimeout=0", "-rest"],                16),
            ("-rpcmaxconnections=64", ["-rpcservertimeout=0", "-rest",
                                       "-rpcmaxconnections=64", "-maxconnections=16"], 64)
        ]:
            self.log.info(f"Using connection limit: {comment}")
            self.restart_node(0, extra_args=extra_args)

            # Close the persistent HTTP connection to this node by replacing it with
            # a new AuthServiceProxy, reducing HTTPServer::GetConnectionsCount() to 0.
            # The new AuthServiceProxy won't actually open an HTTP connection until
            # it needs to send an RPC (for example, to stop the node at the end of the test).
            self.node._rpc = self.node.create_new_rpc_connection(mode="AUTHPROXY")

            MAX_HTTP_CONNECTIONS = limit
            connections = []

            # Connections all succeed up to the limit
            with self.node.assert_debug_log(
                expected_msgs = [f"method=invalidrpc_{i} " for i in range(1, MAX_HTTP_CONNECTIONS + 1)]
            ):
                for i in range(1, MAX_HTTP_CONNECTIONS + 1):
                    conn = BitcoinHTTPConnection(self.node)
                    # Each client makes a unique request so it's easy to find in the log
                    conn.post('/', f'{{"method": "invalidrpc_{i}"}}', connection_header='keep-alive').read()
                    # Start, but don't finish, a second request. The client is
                    # then busy, so it can't be evicted to make room for a new
                    # connection.
                    conn.send_raw(b"GET /rest/")
                    connections.append(conn)

            # The next connection is over the limit, expect it to timeout
            with self.node.assert_debug_log(
                expected_msgs = [],
                unexpected_msgs = ["method=never_accepted", "evicting idle client"]
            ):
                conn = BitcoinHTTPConnection(self.node)
                conn.set_timeout(5)
                assert_raises(TimeoutError, lambda: conn.post('/', '{"method": "never_accepted"}', connection_header='keep-alive').read())

            # No original client was disconnected (checked by the absence of
            # the eviction message above, as sending another request to check
            # the connection would mix with the unfinished one).
            assert_equal(len(connections), MAX_HTTP_CONNECTIONS)

            # Try connecting again, but this time we'll wait for acceptance.
            # Because the send is blocking, we'll execute in a background thread.

            def wait_for_send(conn):
                return conn.get('/rest/blockhashbyheight/0.json').read()

            conn = BitcoinHTTPConnection(self.node)
            executor = concurrent.futures.ThreadPoolExecutor(max_workers=1)
            waiting_request = executor.submit(wait_for_send, conn)

            # We are waiting
            assert not waiting_request.done()

            # Close one of the original connections
            popped_client = connections.pop()
            popped_client.close_sock()

            # The waiting connection gets processed
            delayed_response = waiting_request.result(timeout=5)
            assert "0f9188f13cb7b2c71f2a335e3a4fc328bf5beb436012afca590b1a11466e2206" in delayed_response.decode()

            # Close all remaining connections for clean up
            for client in connections:
                client.close_sock()

    def check_connection_limit_idle_clients(self):
        self.log.info("Check that an idle keep-alive client is evicted to make room for a waiting connection")
        LIMIT = 4
        # Disable the idle timeout, so that only an eviction can free a slot.
        self.restart_node(0, extra_args=["-rpcservertimeout=0", "-rest", f"-rpcmaxconnections={LIMIT}"])
        # Close the persistent HTTP connection to this node, see check_connection_limit().
        self.node._rpc = self.node.create_new_rpc_connection(mode="AUTHPROXY")

        GENESIS_HASH = "0f9188f13cb7b2c71f2a335e3a4fc328bf5beb436012afca590b1a11466e2206"
        connections = []
        for _ in range(LIMIT):
            conn = BitcoinHTTPConnection(self.node)
            # Keep-alive client: the connection stays open after the reply.
            assert GENESIS_HASH in conn.get('/rest/blockhashbyheight/0.json', connection_header='keep-alive').read().decode()
            connections.append(conn)
            # Make the order in which the clients became idle unambiguous.
            time.sleep(0.1)

        # Let all clients be idle for long enough to be evicted
        # (HTTP_MIN_IDLE_FOR_EVICTION is 500 ms).
        time.sleep(1)

        # A new connection is over the limit. The client that has been idle the
        # longest, the first one, is evicted to make room, and the new
        # connection is served without waiting for -rpcservertimeout.
        with self.node.assert_debug_log(expected_msgs=["evicting idle client"]):
            conn = BitcoinHTTPConnection(self.node)
            conn.set_timeout(5)
            assert GENESIS_HASH in conn.get('/rest/blockhashbyheight/0.json').read().decode()

        assert connections[0].sock_closed()
        for client in connections[1:]:
            assert not client.sock_closed()

        # Clean up
        for client in connections[1:] + [conn]:
            client.close_sock()


    def check_connection_limit_close_on_reply(self):
        self.log.info("Check that a connection is closed after its reply while other connections are waiting")
        LIMIT = 4
        # Disable the idle timeout, so that it can't free a slot.
        self.restart_node(0, extra_args=["-rpcservertimeout=0", "-rest", f"-rpcmaxconnections={LIMIT}"])
        # Close the persistent HTTP connection to this node, see check_connection_limit().
        self.node._rpc = self.node.create_new_rpc_connection(mode="AUTHPROXY")

        GENESIS_HASH = "0f9188f13cb7b2c71f2a335e3a4fc328bf5beb436012afca590b1a11466e2206"
        # Fill all slots with busy clients: each one starts, but doesn't
        # finish, a request. Busy clients can't be evicted.
        connections = []
        for _ in range(LIMIT):
            conn = BitcoinHTTPConnection(self.node)
            conn.send_raw(b"GET /rest/blockhashbyheight/0.json HTTP/1.1\r\nHost: localhost\r\n")
            connections.append(conn)

        # A new connection is over the limit and waits. Because the send is
        # blocking, execute it in a background thread.
        waiting = BitcoinHTTPConnection(self.node)
        executor = concurrent.futures.ThreadPoolExecutor(max_workers=1)
        waiting_request = executor.submit(lambda: waiting.get('/rest/blockhashbyheight/0.json').read())
        time.sleep(1)
        assert not waiting_request.done()

        # One of the busy clients finishes its request. As a connection is
        # waiting, its reply tells it that the connection will be closed, and
        # the server closes it once the reply has been sent.
        with self.node.assert_debug_log(expected_msgs=["after the reply, as connections are waiting"]):
            connections[0].send_raw(b"\r\n")
            reply = b""
            while chunk := connections[0].recv_raw():
                reply += chunk
        assert b"Connection: close" in reply
        assert GENESIS_HASH.encode() in reply

        # The freed slot is used by the waiting connection.
        assert GENESIS_HASH in waiting_request.result(timeout=5).decode()

        # Clean up
        for client in connections[1:] + [waiting]:
            client.close_sock()

    def check_pipelined_data_is_throttled(self):
        self.log.info("Check that pipelined data is throttled while a request is in flight")
        self.restart_node(0, extra_args=["-rpcservertimeout=0"])

        conn = BitcoinHTTPConnection(self.node)

        # A blocking RPC request: the server reads it fully and it enters the
        # worker pool as "in flight" (m_req_busy) until a new block arrives.
        tip_height = self.node.getblockcount()
        conn.post_raw('/', f'{{"method": "waitforblockheight", "params": [{tip_height + 1}]}}')

        # The server logs each successful socket read with the peer's address
        # (our ephemeral port) and the connection id. The port uniquely
        # identifies the flood connection's log lines.
        local_port = conn.conn.sock.getsockname()[1]

        # Flood the same connection with big pipelined requests:
        # Large garbage submitblock (just under MAX_BODY_SIZE each, including HTTP/jsonrpc overhead)
        garbage_block = "0" * (MAX_BODY_SIZE - 100)
        body = f'{{"method": "submitblock", "params": ["{garbage_block}"]}}'
        flood = (
            f'POST / HTTP/1.1\r\nAuthorization: Basic {str_to_b64str(conn.authpair)}\r\n'
            f'Content-Length: {len(body)}\r\n\r\n' +
            body
        ).encode("ascii")

        # Save a debug log checkpoint
        dl_start_size = self.node.debug_log_size(encoding="utf-8")

        # Non-blocking send: When the server stops reading from the buffer,
        # Python will raise an error. That stop could be due to actual
        # backpressure from the server or any other throttle in the TCP chain.
        # If the socket was set to blocking, we would have to wait for a timeout.
        conn.conn.sock.setblocking(False)

        # Use a background thread to push flood data until either an absurd
        # limit has been reached (server is not throttling) or the foreground
        # thread has determined that the server is throttling correctly.
        # We can't rely on TCP backpressure at the client socket to assert
        # server behavior because different platforms (macos in particular)
        # like to open and close the TCP window size based on heuristics
        # out of our control, and delay transmission when windows get too small.
        flood_stop = threading.Event()

        def send_flood(self, conn):
            sent_total = 0
            blocked = False
            while not flood_stop.is_set():
                try:
                    sent = conn.conn.sock.send(flood)
                    sent_total += sent
                    blocked = False
                    self.log.debug(f"Client sent {sent} bytes (total {sent_total})")
                except BlockingIOError:
                    if not blocked:
                        blocked = True
                        self.log.debug(f"Client socket blocked after sending {sent_total} bytes")
                if sent_total > len(flood) * 10:
                    raise Exception(f"Client sent too much data: {sent_total} bytes")
                flood_stop.wait(0.05)

        executor = concurrent.futures.ThreadPoolExecutor(max_workers=1)
        flood_thread = executor.submit(
            send_flood,
            self,
            conn)

        # Now watch the server-side read counter for this connection. While a
        # request is in flight the throttled server should stop reading.
        # Expect a 5-second stall sometime within the timeout factor. That gives
        # the flood thread plenty of time to trigger the throttle.
        prev_total = -1
        total = 0
        buffered = 0

        def progress_stalled():
            nonlocal buffered, total, prev_total

            # Check the background thread for assertion errors
            if flood_thread.done():
                flood_thread.result()

            with open(self.node.debug_log_path, encoding="utf-8", errors="replace") as dl:
                # Skip everything written before the flood started.
                dl.seek(dl_start_size)
                log = dl.read()
                matches = re.findall(
                    rf"Received \d+ bytes from [^\s]*:{local_port} \(id=\d+\): total=(\d+) buffered=(\d+)",
                    log)
                total = max((int(m[0]) for m in matches), default=total)
                buffered = max((int(m[1]) for m in matches), default=buffered)
                if total == prev_total and total > 0:
                    return True
                prev_total = total
                self.log.debug(f"Server read {total} bytes, {buffered} buffered")
                return False

        try:
            self.wait_until(progress_stalled, check_interval=5)
        finally:
            # Stop the flooding thread.
            # Wait for it without a timeout so it can't turn an
            # already-passed verdict into a spurious TimeoutError. If the flood
            # thread hit its own assertion (server never throttled), result()
            # re-raises it here.
            flood_stop.set()
            flood_thread.result()
            executor.shutdown(wait=True)

        self.log.info(
            f"Pipelined flood: server received {total} bytes, buffered {buffered} bytes "
            "before the read throttle engaged.")

        # Unblock the client request queue.
        conn.conn.sock.settimeout(10)
        generated_block = self.generate(self.node, 1, sync_fun=self.no_op)[0]
        # First reply is for the blocking request.
        response = conn.recv_raw().decode()
        assert generated_block in response


    def check_slow_read_throttle(self):
        self.log.info("Check that request processing is throttled if the client is not draining the socket")
        self.restart_node(0, extra_args=["-rest=1"])
        # Generate a big block
        self.wallet = MiniWallet(self.node)
        mine_large_block(self, self.wallet, self.node)
        big_block_hash = self.node.getbestblockhash()

        conn = BitcoinHTTPConnection(self.node)

        # Request the big block JSON once to check its size and establish the connection
        URI = f"/rest/block/{big_block_hash}.json"
        response_body_size = len(conn.get(URI).read())
        assert response_body_size > 7 * 1024 * 1024, f"Big block JSON response size is {response_body_size} bytes"

        # Prepare a batch of requests. We want to fill up at
        # least one server-side read operation (about 65kB, see HTTPRemoteClient::Receive()).
        single_req = f"GET {URI} HTTP/1.1\r\nHost: somehost\r\n\r\n"
        num_req = 0x10000 // len(single_req)
        batch = single_req * num_req
        self.log.info(f"Sending {num_req} big block JSON requests")

        # Save a debug log checkpoint
        dl_start_size = self.node.debug_log_size(encoding="utf-8")

        # Send the batch but do not read any of the responses, leaving
        # that data on the server-side of the socket.
        conn.send_raw(batch.encode("ascii"))

        # Open the debug log and count how many of the batch requests were processed.
        # Expect progress to stall after a few seconds.
        count = 0
        prev_count = -1
        min_count = MAX_BODY_SIZE // response_body_size

        def progress_stalled():
            nonlocal count, prev_count
            with open(self.node.debug_log_path, encoding="utf-8", errors="replace") as dl:
                dl.seek(dl_start_size)
                count = dl.read().count(f"Received a GET request for {URI} ")
                if count == prev_count and count > min_count:
                    self.log.info(f"Response progress stalled after {count} requests were handled.")
                    assert count < num_req, f"Server handled the whole batch of {num_req}: nothing was throttled"
                    return True
                prev_count = count
                return False

        # Large enough interval, to ensure throttling occurred, rather than
        # merely slow JSON serialization.
        self.wait_until(progress_stalled, check_interval=5)

        # Drain the responses that were handled up to the stall point,
        # plus a few more to confirm that pulling out the cork restores the flow.
        conn.conn.sock.settimeout(10 * self.options.timeout_factor)
        num_res = 0
        while num_res < count + 2:
            response = conn.conn.sock.recv(10 * 1024 * 1024)
            num_res += response.count(b"HTTP/1.1 200")
        self.log.info(f"Drained {num_res} responses")

if __name__ == '__main__':
    HTTPBasicsTest(__file__).main()
