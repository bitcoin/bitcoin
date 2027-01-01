// Copyright (c) 2012-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <httpserver.h>
#include <rpc/protocol.h>
#include <test/util/common.h>
#include <test/util/logging.h>
#include <test/util/net.h>
#include <test/util/setup_common.h>
#include <util/check.h>
#include <util/overflow.h>
#include <util/string.h>
#include <util/threadpool.h>

#include <boost/test/unit_test.hpp>

#include <memory>
#include <string_view>

using util::LineReader;
using namespace bitcoin_http;

// HTTP request captured from bitcoin-cli
constexpr std::string_view full_request = "POST / HTTP/1.1\r\n"
                                          "Host: 127.0.0.1\r\n"
                                          "Connection: close\r\n"
                                          "Content-Type: application/json\r\n"
                                          "Authorization: Basic X19jb29raWVfXzo5OGQ5ODQ3MWNmNjg0NzAzYTkzN2EzNzk0ZDFlODQ1NjZmYTRkZjJiMzFkYjhhODI4ZGY4MjVjOTg5ZGI4OTVl\r\n"
                                          "Content-Length: 46\r\n"
                                          "\r\n"
                                          R"({"method":"getblockcount","params":[],"id":1})""\n";

BOOST_FIXTURE_TEST_SUITE(httpserver_tests, SocketTestingSetup)

BOOST_AUTO_TEST_CASE(test_query_parameters)
{
    std::string uri {};

    // Tolerate a URI with invalid characters (% not followed by hex digits)
    uri = "/rest/endpoint/someresource.json?p1=v1&p2=v2%";
    BOOST_CHECK_EQUAL(GetQueryParameterFromUri(uri, "p1"), "v1");
    BOOST_CHECK_EQUAL(GetQueryParameterFromUri(uri, "p2"), "v2%");

    // No parameters
    uri = "localhost:8080/rest/headers/someresource.json";
    BOOST_CHECK(!GetQueryParameterFromUri(uri, "p1"));

    // Single parameter
    uri = "localhost:8080/rest/endpoint/someresource.json?p1=v1";
    BOOST_CHECK_EQUAL(GetQueryParameterFromUri(uri, "p1"), "v1");
    BOOST_CHECK(!GetQueryParameterFromUri(uri, "p2"));

    // Multiple parameters
    uri = "/rest/endpoint/someresource.json?p1=v1&p2=v2";
    BOOST_CHECK_EQUAL(GetQueryParameterFromUri(uri, "p1"), "v1");
    BOOST_CHECK_EQUAL(GetQueryParameterFromUri(uri, "p2"), "v2");

    // If the query string contains duplicate keys, the first value is returned
    uri = "/rest/endpoint/someresource.json?p1=v1&p1=v2";
    BOOST_CHECK_EQUAL(GetQueryParameterFromUri(uri, "p1"), "v1");

    // Invalid query string syntax is the same as not having parameters
    uri = "/rest/endpoint/someresource.json&p1=v1&p2=v2";
    BOOST_CHECK(!GetQueryParameterFromUri(uri, "p1"));

    // Multiple parameters, some characters encoded
    uri = "/rest/endpoint/someresource.json?p1=v1%20&p2=100%25";
    BOOST_CHECK_EQUAL(GetQueryParameterFromUri(uri, "p1"), "v1 ");
    BOOST_CHECK_EQUAL(GetQueryParameterFromUri(uri, "p2"), "100%");

    // Encoded query delimiters are part of the parameter value, not structure.
    uri = "/rest/endpoint/someresource.json?p=a%26b%3Dc%23frag&other=x";
    BOOST_CHECK_EQUAL(GetQueryParameterFromUri(uri, "p"), "a&b=c#frag");
    BOOST_CHECK_EQUAL(GetQueryParameterFromUri(uri, "other"), "x");

    // An encoded question mark in the path does not introduce a query section.
    uri = "/rest/endpoint/someresource.json%3Fp1%3Dv1%26p2%3D100%25";
    BOOST_CHECK(!GetQueryParameterFromUri(uri, "p1"));
}

BOOST_AUTO_TEST_CASE(http_headers_tests)
{
    {
        // Writing response headers
        HTTPHeaders headers{};
        BOOST_CHECK(!headers.FindFirst("Cache-Control"));
        headers.Write("Cache-Control", "no-cache");
        // Check case-insensitive key matching
        BOOST_CHECK_EQUAL(headers.FindFirst("Cache-Control"), "no-cache");
        BOOST_CHECK_EQUAL(headers.FindFirst("cache-control"), "no-cache");
        // Additional values are appended, compared case-insensitive
        headers.Write("cache-control", "max-age=60");
        BOOST_CHECK_EQUAL(headers.FindFirst("Cache-Control"), "no-cache");
        BOOST_CHECK((headers.FindAll("Cache-Control") == std::vector<std::string_view>{"no-cache", "max-age=60"}));
        // Add a few more
        headers.Write("Pie", "apple");
        headers.Write("Sandwich", "ham");
        headers.Write("Coffee", "black");
        BOOST_CHECK_EQUAL(headers.FindFirst("Pie"), "apple");
        // Remove
        headers.RemoveAll("Pie");
        BOOST_CHECK(!headers.FindFirst("Pie"));
        // Combine for transmission
        std::string headers_string{headers.Stringify()};
        BOOST_CHECK_EQUAL(headers_string, "Cache-Control: no-cache\r\n"
                                          "cache-control: max-age=60\r\n"
                                          "Sandwich: ham\r\n"
                                          "Coffee: black\r\n"
                                          "\r\n");
    }
    {
        // Reading request headers captured from bitcoin-cli
        constexpr std::string_view bitcoin_cli_headers = "Host: 127.0.0.1\r\n"
                                                         "Connection: close\r\n"
                                                         "Content-Type: application/json\r\n"
                                                         "Authorization: Basic X19jb29raWVfXzozYzJkNTAxNDFlMGJiYmVhMTI5ODg3NzI5MTM3NTRmNThkNjc2OWMwZTYxZjgzNTgyNzEwYTY1OGRkYjVmZGQ3\r\n"
                                                         "Content-Length: 46\r\n";
        util::LineReader reader(bitcoin_cli_headers, /*max_line_length=*/MAX_HEADERS_SIZE);
        HTTPHeaders headers{};
        headers.Read(reader);
        BOOST_CHECK_EQUAL(headers.FindFirst("Host"), "127.0.0.1");
        BOOST_CHECK_EQUAL(headers.FindFirst("Connection"), "close");
        BOOST_CHECK_EQUAL(headers.FindFirst("Content-Type"), "application/json");
        BOOST_CHECK_EQUAL(headers.FindFirst("Authorization"), "Basic X19jb29raWVfXzozYzJkNTAxNDFlMGJiYmVhMTI5ODg3NzI5MTM3NTRmNThkNjc2OWMwZTYxZjgzNTgyNzEwYTY1OGRkYjVmZGQ3");
        BOOST_CHECK_EQUAL(headers.FindFirst("Content-Length"), "46");
        BOOST_CHECK(!headers.FindFirst("Pizza"));
    }
    // Ensure invalid headers are rejected
    {
        // missing a colon
        util::LineReader reader{"key value\n", /*max_line_length=*/MAX_HEADERS_SIZE};
        BOOST_CHECK_EXCEPTION(HTTPHeaders{}.Read(reader), std::runtime_error, HasReason{"HTTP header missing colon (:)"});
    }
    {
        // missing a key
        util::LineReader reader{":value\n", /*max_line_length=*/MAX_HEADERS_SIZE};
        BOOST_CHECK_EXCEPTION(HTTPHeaders{}.Read(reader), std::runtime_error, HasReason{"Empty HTTP header name"});
    }
    {
        // contains NUL
        util::LineReader reader{std::string_view{"X-Custom: foo\0bar\n", 18}, /*max_line_length=*/MAX_HEADERS_SIZE};
        BOOST_CHECK_EXCEPTION(HTTPHeaders{}.Read(reader), std::runtime_error, HasReason{"Header contains invalid character"});
    }
    {
        // contains bare \r (not followed by \n)
        util::LineReader reader{std::string_view{"X-Custom: foo\rbar\n"}, /*max_line_length=*/MAX_HEADERS_SIZE};
        BOOST_CHECK_EXCEPTION(HTTPHeaders{}.Read(reader), std::runtime_error, HasReason{"Header contains invalid character"});
    }
    {
        // contains odd \r preceding the expected CRLF
        util::LineReader reader{"X-Custom: foo\r\r\n", /*max_line_length=*/MAX_HEADERS_SIZE};
        BOOST_CHECK_EXCEPTION(HTTPHeaders{}.Read(reader), std::runtime_error, HasReason{"Header contains invalid character"});
    }
    {
        // key contains whitespace
        util::LineReader reader{"key : value\n", /*max_line_length=*/MAX_HEADERS_SIZE};
        BOOST_CHECK_EXCEPTION(HTTPHeaders{}.Read(reader), std::runtime_error, HasReason{"Invalid header field-name contains whitespace"});
    }
    {
        // Individual lines are below MAX_HEADERS_SIZE but the total is excessive
        std::string lines;
        lines.reserve(820 * 10);
        for (int i = 0; i < 820; ++i) {
            lines.append("key:value\n");
        }
        std::string_view excessive_headers{lines};
        BOOST_CHECK_GT(excessive_headers.size(), MAX_HEADERS_SIZE);
        util::LineReader reader{excessive_headers, /*max_line_length=*/MAX_HEADERS_SIZE};
        BOOST_CHECK_EXCEPTION(HTTPHeaders{}.Read(reader), std::runtime_error, HasReason{"HTTP headers exceed size limit"});
    }
    {
        // Ok
        util::LineReader reader{"key: value\n", /*max_line_length=*/MAX_HEADERS_SIZE};
        HTTPHeaders headers{};
        headers.Read(reader);
        BOOST_CHECK_EQUAL(headers.FindFirst("key"), "value");
    }
}

BOOST_AUTO_TEST_CASE(http_response_tests)
{
    // Typical HTTP 1.1 response headers
    HTTPHeaders headers{};
    headers.Write("Content-Length", "41");

    // Response points to headers which already exist because some of them
    // are set before we even know what the response will be.
    HTTPResponse res;
    res.version = {.major = 1, .minor = 1};
    res.status = HTTP_OK;
    res.headers = std::move(headers);
    BOOST_CHECK_EQUAL(
        res.StringifyHeaders(),
        "HTTP/1.1 200 OK\r\n"
        "Content-Length: 41\r\n"
        "\r\n");
}

BOOST_AUTO_TEST_CASE(http_request_tests)
{
    {
        HTTPRequest req;
        LineReader reader(full_request, MAX_HEADERS_SIZE);
        BOOST_CHECK_EQUAL(req.Load(reader), HTTPRequest::State::Complete);
        BOOST_CHECK_EQUAL(req.GetRequestMethod(), HTTPRequestMethod::POST);
        BOOST_CHECK_EQUAL(req.GetURI(), "/");
        BOOST_CHECK_EQUAL(req.GetVersion().major, 1);
        BOOST_CHECK_EQUAL(req.GetVersion().minor, 1);
        BOOST_CHECK_EQUAL(req.GetHeader("Host"), "127.0.0.1");
        BOOST_CHECK_EQUAL(req.GetHeader("Connection"), "close");
        BOOST_CHECK_EQUAL(req.GetHeader("Content-Type"), "application/json");
        BOOST_CHECK_EQUAL(req.GetHeader("Authorization"), "Basic X19jb29raWVfXzo5OGQ5ODQ3MWNmNjg0NzAzYTkzN2EzNzk0ZDFlODQ1NjZmYTRkZjJiMzFkYjhhODI4ZGY4MjVjOTg5ZGI4OTVl");
        BOOST_CHECK_EQUAL(req.GetHeader("Content-Length"), "46");
        BOOST_CHECK_EQUAL(req.ReadBody(), R"({"method":"getblockcount","params":[],"id":1})""\n");
    }
    {
        // Malformed: no spaces between data
        HTTPRequest req;
        LineReader reader("GET/HTTP/1.0\r\nHost: 127.0.0.1\r\n\r\n", MAX_HEADERS_SIZE);
        BOOST_CHECK_EXCEPTION(req.Load(reader), std::runtime_error, HasReason{"HTTP request line too short"});
    }
    {
        // Malformed: too many spaces
        HTTPRequest req;
        LineReader reader("GET / HTTP / 1.0\r\nHost: 127.0.0.1\r\n\r\n", MAX_HEADERS_SIZE);
        BOOST_CHECK_EXCEPTION(req.Load(reader), std::runtime_error, HasReason{"HTTP request line malformed"});
    }
    {
        // Malformed: slash missing before version
        HTTPRequest req;
        LineReader reader("GET / HTTP1.0\r\nHost: 127.0.0.1\r\n\r\n", MAX_HEADERS_SIZE);
        BOOST_CHECK_EXCEPTION(req.Load(reader), std::runtime_error, HasReason{"HTTP request line too short"});
    }
    {
        // Malformed: no decimal in version
        HTTPRequest req;
        LineReader reader("GET / HTTP/11\r\nHost: 127.0.0.1\r\n\r\n", MAX_HEADERS_SIZE);
        BOOST_CHECK_EXCEPTION(req.Load(reader), std::runtime_error, HasReason{"HTTP request line too short"});
    }
    {
        // Malformed: version is not a number
        HTTPRequest req;
        LineReader reader("GET / HTTP/1.x\r\nHost: 127.0.0.1\r\n\r\n", MAX_HEADERS_SIZE);
        BOOST_CHECK_EXCEPTION(req.Load(reader), std::runtime_error, HasReason{"HTTP bad version"});
    }
    {
        // Malformed: version is out of range
        HTTPRequest req;
        LineReader reader("GET / HTTP/2.0\r\nHost: 127.0.0.1\r\n\r\n", MAX_HEADERS_SIZE);
        BOOST_CHECK_EXCEPTION(req.Load(reader), std::runtime_error, HasReason{"HTTP bad version"});
    }
    {
        // Malformed: version is out of range
        HTTPRequest req;
        LineReader reader("GET / HTTP/0.9\r\nHost: 127.0.0.1\r\n\r\n", MAX_HEADERS_SIZE);
        BOOST_CHECK_EXCEPTION(req.Load(reader), std::runtime_error, HasReason{"HTTP bad version"});
    }
    {
        // Malformed: version is out of range
        HTTPRequest req;
        LineReader reader("GET / HTTP/-1.0\r\nHost: 127.0.0.1\r\n\r\n", MAX_HEADERS_SIZE);
        BOOST_CHECK_EXCEPTION(req.Load(reader), std::runtime_error, HasReason{"HTTP bad version"});
    }
    {
        // Malformed: version is not exactly two integers and a dot
        HTTPRequest req;
        LineReader reader("GET / HTTP/1.00\r\nHost: 127.0.0.1\r\n\r\n", MAX_HEADERS_SIZE);
        BOOST_CHECK_EXCEPTION(req.Load(reader), std::runtime_error, HasReason{"HTTP bad version"});
    }
    {
        // Malformed: contains NUL
        HTTPRequest req;
        LineReader reader{std::string_view{"GET /safe\0/etc/passwd HTTP/1.00\r\nHost: 127.0.0.1\r\n\r\n", 50}, MAX_HEADERS_SIZE};
        BOOST_CHECK_EXCEPTION(req.Load(reader), std::runtime_error, HasReason{"Invalid request line contains NUL"});
    }
    {
        // Malformed: differing Content-Length values, case insensitive
        constexpr std::string_view differing_length = "GET / HTTP/1.1\n"
                                                      "Host: 127.0.0.1\n"
                                                      "Content-Length: 8\n"
                                                      "content-length: 9\n\n"
                                                      "12345678";
        HTTPRequest req;
        util::LineReader reader{differing_length, /*max_line_length=*/MAX_HEADERS_SIZE};
        BOOST_CHECK_EXCEPTION(req.Load(reader), std::runtime_error, HasReason{"Differing Content-Length values"});
    }
    {
        // Ok: multiple same Content-Length values
        constexpr std::string_view differing_length = "GET / HTTP/1.1\n"
                                                      "Host: 127.0.0.1\n"
                                                      "Content-Length: 8\n"
                                                      "content-length: 8\n\n"
                                                      "12345678";
        HTTPRequest req;
        util::LineReader reader{differing_length, /*max_line_length=*/MAX_HEADERS_SIZE};
        BOOST_CHECK_EQUAL(req.Load(reader), HTTPRequest::State::Complete);
    }
    {
        // Ok
        HTTPRequest req;
        LineReader reader("GET / HTTP/1.0\r\nHost: 127.0.0.1\r\n\r\n", MAX_HEADERS_SIZE);
        BOOST_CHECK_EQUAL(req.Load(reader), HTTPRequest::State::Complete);
        BOOST_CHECK_EQUAL(req.GetRequestMethod(), HTTPRequestMethod::GET);
        BOOST_CHECK_EQUAL(req.GetURI(), "/");
        BOOST_CHECK_EQUAL(req.GetVersion().major, 1);
        BOOST_CHECK_EQUAL(req.GetVersion().minor, 0);
        BOOST_CHECK_EQUAL(req.GetHeader("Host"), "127.0.0.1");
        // no body is OK
        BOOST_CHECK_EQUAL(req.ReadBody(), "");
    }
    {
        // Malformed: missing colon
        HTTPRequest req;
        LineReader reader("GET / HTTP/1.0\r\nHost=127.0.0.1\r\n\r\n", MAX_HEADERS_SIZE);
        BOOST_CHECK_EXCEPTION(req.Load(reader), std::runtime_error, HasReason{"HTTP header missing colon (:)"});
    }
    {
        // We might not have received enough data from the client which is not
        // an error. We return false so the caller can try again later when the
        // buffer has more data.
        HTTPRequest req;
        LineReader reader("GET / HTTP/1.0\r\nHost: ", MAX_HEADERS_SIZE);
        BOOST_CHECK_EQUAL(req.Load(reader), HTTPRequest::State::NeedsHeaders);
    }
    {
        // No Content-Length: body is not read
        HTTPRequest req;
        LineReader reader("GET / HTTP/1.0\r\n\r\n" R"({"method":"getblockcount"})", MAX_HEADERS_SIZE);
        BOOST_CHECK_EQUAL(req.Load(reader), HTTPRequest::State::Complete);
        // Don't try to read request body if Content-Length is missing
        BOOST_CHECK_EQUAL(req.ReadBody(), "");
    }
    {
        // Malformed: Content-Length is not a number
        HTTPRequest req;
        LineReader reader("GET / HTTP/1.0\r\nContent-Length: eleven\r\n\r\n" R"({"method":"getblockcount"})", MAX_HEADERS_SIZE);
        BOOST_CHECK_EXCEPTION(req.Load(reader), std::runtime_error, HasReason{"Cannot parse Content-Length value"});
    }
    {
        // Malformed: Content-Length is negative
        HTTPRequest req;
        LineReader reader("GET / HTTP/1.0\r\nContent-Length: -8\r\n\r\n" R"({"method":"getblockcount"})", MAX_HEADERS_SIZE);
        BOOST_CHECK_EXCEPTION(req.Load(reader), std::runtime_error, HasReason{"Cannot parse Content-Length value"});
    }
    {
        // Content-Length exceeds limit
        constexpr auto excessive_size{MAX_BODY_SIZE + 1};
        std::string huge_body(excessive_size, 'x');
        const std::string request{"GET / HTTP/1.0\r\nContent-Length: " + util::ToString(excessive_size) + "\r\n\r\n" + std::move(huge_body)};
        HTTPRequest req;
        LineReader reader(request, MAX_HEADERS_SIZE);
        BOOST_CHECK_EXCEPTION(req.Load(reader), ContentTooLargeError, HasReason{"Max body size exceeded"});
    }
    {
        // Content-Length exactly on the limit
        std::string max_body(MAX_BODY_SIZE, 'x');
        const std::string request{"GET / HTTP/1.0\r\nContent-Length: " + util::ToString(MAX_BODY_SIZE) + "\r\n\r\n" + std::move(max_body)};
        HTTPRequest req;
        LineReader reader(request, MAX_HEADERS_SIZE);
        BOOST_CHECK_EQUAL(req.Load(reader), HTTPRequest::State::Complete);
    }
    {
        // Content-Length indicates more data than we have in the buffer.
        // Not an error; we wait for more data before completing the body.
        HTTPRequest req;
        LineReader reader("GET / HTTP/1.0\r\nContent-Length: 1024\r\n\r\n" R"({"method":"getblockcount"})", MAX_HEADERS_SIZE);
        BOOST_CHECK_EQUAL(req.Load(reader), HTTPRequest::State::NeedsBody);
    }
    {
        // Support "chunked" transfer. Chunk lengths are ascii-encoded hex integers, whitespace ignored
        HTTPRequest req;
        std::string_view ok_chunked = "GET / HTTP/1.0\n"
                                      "Transfer-Encoding: chunked\n"
                                      "\n"
                                      "10\n"
                                      R"({"method":"getbl)""\n"
                                      "   a    \n"
                                      R"(ockcount"})""\n"
                                      "0\n"
                                      "\n";
        LineReader reader(ok_chunked, MAX_HEADERS_SIZE);
        BOOST_CHECK_EQUAL(req.Load(reader), HTTPRequest::State::Complete);
        BOOST_CHECK_EQUAL(req.ReadBody(), R"({"method":"getblockcount"})");
    }
    {
        // Prevent "chunked" transfer from exceeding size limit
        HTTPRequest req;
        std::string_view excessive_chunk_size = "GET / HTTP/1.0\n"
                                                "Transfer-Encoding: chunked\n"
                                                "\n"
                                                "10\n"
                                                R"({"method":"getbl)""\n"
                                                "20000000\n"
                                                R"(ockcount"})""\n"
                                                "0\n"
                                                "\n";
        LineReader reader(excessive_chunk_size, MAX_HEADERS_SIZE);
        BOOST_CHECK_EXCEPTION(req.Load(reader), ContentTooLargeError, HasReason{"Chunk will exceed max body size"});
    }
    {
        // Allow (but ignore) Chunk Extensions
        HTTPRequest req;
        std::string_view ok_chunked = "GET / HTTP/1.0\n"
                                      "Transfer-Encoding: chunked\n"
                                      "\n"
                                      "10;sha256=715790e8a3b09d704ac9641f42d183a5ebc5fd939663de23da548519ac2165e5\n"
                                      R"({"method":"getbl)""\n"
                                      "   a   ;    compressed\n"
                                      R"(ockcount"})""\n"
                                      "0;why;would;anyone;do;this;\n"
                                      "Expires: Wed, 21 Oct 2026 07:28:00 GMT\n"
                                      "\n";
        LineReader reader(ok_chunked, MAX_HEADERS_SIZE);
        BOOST_CHECK_EQUAL(req.Load(reader), HTTPRequest::State::Complete);
        BOOST_CHECK_EQUAL(req.ReadBody(), R"({"method":"getblockcount"})");
        // Chunk Trailer was parsed, but ignored
        BOOST_CHECK_EQUAL(reader.Remaining(), 0);
        BOOST_CHECK(!req.GetHeader("Expires"));
    }
    {
        // Invalid "chunked" transfer, using roman numerals instead of hex for chunk length
        HTTPRequest req;
        std::string_view invalid_chunked = "GET / HTTP/1.0\n"
                                           "Transfer-Encoding: chunked\n"
                                           "\n"
                                           "XVI\n"
                                           R"({"method":"getbl)""\n"
                                           "X\n"
                                           R"(ockcount"})""\n"
                                           "0\n"
                                           "\n";
        LineReader reader(invalid_chunked, MAX_HEADERS_SIZE);
        BOOST_CHECK_EXCEPTION(req.Load(reader), std::runtime_error, HasReason{"Cannot parse chunk length value"});
    }
    {
        // Invalid "chunked" transfer, missing chunk termination \n
        HTTPRequest req;
        std::string_view invalid_chunked = "GET / HTTP/1.0\n"
                                           "Transfer-Encoding: chunked\n"
                                           "\n"
                                           "10\n"
                                           R"({"method":"getbl)"
                                           "a\n" // interpreted as extra data at the end of `0x10`-sized chunk
                                           R"(ockcount"})"
                                           "0\n"
                                           "\n";
        LineReader reader(invalid_chunked, MAX_HEADERS_SIZE);
        BOOST_CHECK_EXCEPTION(req.Load(reader), std::runtime_error, HasReason{"Improperly terminated chunk"});
    }
}

// A client with a receive buffer for the requests to read from, plus a hook for
// the idle timestamp the I/O loop would otherwise set.
class DummyClient : public HTTPRemoteClient
{
public:
    DummyClient()
        : HTTPRemoteClient{/*id=*/0, /*addr=*/CService(), /*socket=*/CreateSock(/*domain=*/0, /*type=*/0, /*protocol=*/0)} {}

    void Receive(std::string_view s)
    {
        MutateRecvBuffer().append(s);
    }

    // Pretend bytes moved in either direction at `when`, as
    // HTTPRemoteClient::Receive() and MaybeSendBytesFromBuffer() do when they
    // reset the idle timer.
    using HTTPRemoteClient::SetIdleSince;
};

BOOST_AUTO_TEST_CASE(http_request_state_tests)
{
    using enum HTTPRequest::State;

    {
        // Step through state machine
        HTTPRequest req;
        BOOST_CHECK_EQUAL(req.GetState(), Init);

        {
            util::LineReader reader{"POST / HTTP/1.0\n", /*max_line_length=*/MAX_HEADERS_SIZE};
            BOOST_CHECK_EQUAL(req.Load(reader), NeedsHeaders);
        }
        {
            util::LineReader reader{"Host: 127.0.0.1\n"
                                    "Content-Length: 10\n\n",
                                    /*max_line_length=*/MAX_HEADERS_SIZE};
            BOOST_CHECK_EQUAL(req.Load(reader), NeedsBody);
        }
        {
            util::LineReader reader{"I miss you\n",
                                    /*max_line_length=*/MAX_HEADERS_SIZE};
            BOOST_CHECK_EQUAL(req.Load(reader), Complete);
        }
    }
    {
        // Read body over multiple data pushes, multiple requests in same push
        std::shared_ptr<DummyClient> client{std::make_shared<DummyClient>()};
        BOOST_CHECK(!client->GetRequest());

        client->Receive("POST / HTTP/1.0\n"
                        "Host: 127.0.0.1\n"
                        "Content-Length: 10\n\n"
                        "I miss");
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        // Because of the Content-Length header we know the body is not complete
        BOOST_CHECK_EQUAL(client->GetRequest()->GetState(), NeedsBody);

        // Finish sending first request and include second request in the same buffer
        client->Receive(" you"
                        "GET /endpoint HTTP/1.0\n\n");
        auto req{HTTPRemoteClient::TryReadRequest(client)};
        BOOST_REQUIRE(req);
        BOOST_CHECK_EQUAL(req->GetState(), Complete);
        BOOST_CHECK_EQUAL(req->GetURI(), "/");
        BOOST_CHECK(!client->GetRequest());
        BOOST_CHECK_EQUAL(req->ReadBody(), "I miss you");
        req->WriteReply(HTTP_OK, ""); // Mark client as no longer busy
        // Next request sitting in buffer
        BOOST_CHECK_EQUAL(client->GetRecvBuffer().size(), 24);

        // Read second request
        req = HTTPRemoteClient::TryReadRequest(client);
        BOOST_REQUIRE(req);
        BOOST_CHECK(!client->GetRequest());
        BOOST_CHECK_EQUAL(req->GetState(), Complete);
        BOOST_CHECK_EQUAL(req->GetURI(), "/endpoint");
        BOOST_CHECK_EQUAL(req->ReadBody().size(), 0);
        // Buffer is cleared
        BOOST_CHECK_EQUAL(client->GetRecvBuffer().size(), 0);
    }
    {
        // A Content-Length body is drained out of the receive buffer as it
        // arrives, instead of accumulating there until the request is complete.

        std::shared_ptr<DummyClient> client{std::make_shared<DummyClient>()};
        BOOST_CHECK(!client->GetRequest());

        client->Receive("POST / HTTP/1.0\n"
                        "Content-Length: 30000\n\n");
        HTTPRemoteClient::TryReadRequest(client);
        BOOST_CHECK_EQUAL(client->GetRequest()->GetState(), NeedsBody);

        // Body arrives in 10kB pieces. Each one is copied onto m_body and
        // erased from the receive buffer, which never holds more than one piece.
        for (int i = 1; i <= 3; ++i) {
            client->Receive(std::string(10000, 'x'));
            BOOST_CHECK_EQUAL(client->GetRecvBuffer().size(), 10000);
            auto req{HTTPRemoteClient::TryReadRequest(client)};
            if (i < 3) {
                BOOST_CHECK(!req.get());
                BOOST_CHECK_EQUAL(client->GetRequest()->ReadBody().size(), 10000 * i);
            } else {
                BOOST_CHECK(req.get());
                BOOST_CHECK_EQUAL(req->ReadBody().size(), 10000 * i);
                BOOST_CHECK_EQUAL(req->GetState(), Complete);
                BOOST_CHECK(!client->GetRequest());
            }
            BOOST_CHECK_EQUAL(client->GetRecvBuffer().size(), 0);
        }
    }
    {
        // A body sent in the same push as the next request is split correctly
        std::shared_ptr<DummyClient> client{std::make_shared<DummyClient>()};
        BOOST_CHECK(!client->GetRequest());

        client->Receive("POST / HTTP/1.0\n"
                        "Content-Length: 4\n\n"
                        "body"
                        "GET /next HTTP/1.0\n\n");
        auto req{HTTPRemoteClient::TryReadRequest(client)};
        BOOST_CHECK_EQUAL(req->GetState(), Complete);
        BOOST_CHECK_EQUAL(req->ReadBody(), "body");
        // Only the second request is left over
        BOOST_CHECK_EQUAL(client->GetRecvBuffer().size(), 20);
    }
    {
        // Chunked transfer with state
        std::shared_ptr<DummyClient> client{std::make_shared<DummyClient>()};
        BOOST_CHECK(!client->GetRequest());

        // First chunk is incomplete
        client->Receive("GET / HTTP/1.0\n"
                        "Transfer-Encoding: chunked\n"
                        "\n"
                        "10\n"
                        R"({"method)");
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        BOOST_REQUIRE(client->GetRequest()->GetChunkSize());
        BOOST_CHECK_EQUAL(*client->GetRequest()->GetChunkSize(), 16);
        BOOST_CHECK_EQUAL(client->GetRequest()->GetChunkProgress(), 8);
        BOOST_CHECK_EQUAL(client->GetRequest()->ReadBody().size(), 8);
        BOOST_CHECK_EQUAL(client->GetRequest()->GetState(), NeedsBody);

        // More data arrives, chunk is completed.
        client->Receive(R"(":"getbl)""\n");
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        // State is reset
        BOOST_CHECK(!client->GetRequest()->GetChunkSize());
        BOOST_CHECK_EQUAL(client->GetRequest()->GetChunkProgress(), 0);
        // New data is added to body but body is still incomplete
        BOOST_CHECK_EQUAL(client->GetRequest()->ReadBody().size(), 16);
        BOOST_CHECK_EQUAL(client->GetRequest()->GetState(), NeedsBody);

        // Next chunk arrives without terminal CRLF
        client->Receive("a\n"
                        R"(ockcount"})");
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        BOOST_CHECK(client->GetRequest()->GetChunkSize());
        BOOST_CHECK_EQUAL(*client->GetRequest()->GetChunkSize(), 10);
        BOOST_CHECK_EQUAL(client->GetRequest()->GetChunkProgress(), 10);
        BOOST_CHECK_EQUAL(client->GetRequest()->ReadBody().size(), 26);
        BOOST_CHECK_EQUAL(client->GetRequest()->GetState(), NeedsBody);

        // Chunk terminal CRLF arrives with final (size 0) chunk
        client->Receive("\n0\n\n");
        auto req{HTTPRemoteClient::TryReadRequest(client)};
        // Body size hasn't changed
        BOOST_CHECK_EQUAL(req->ReadBody().size(), 26);
        // We're done
        BOOST_CHECK_EQUAL(req->GetState(), Complete);
        BOOST_CHECK_EQUAL(req->ReadBody(), R"({"method":"getblockcount"})");
    }
    {
        // Invalid headers: error state stops reading
        std::shared_ptr<DummyClient> client{std::make_shared<DummyClient>()};

        // Request is in the buffer
        client->Receive("POST / HTTP/1.0\n"
                        "Host: 127.0.0.1\n");
        BOOST_CHECK(!client->GetRecvBuffer().empty());
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        BOOST_CHECK_EQUAL(client->GetRequest()->GetState(), NeedsHeaders);
        client->Receive("Invalid header with no colon\n"
                        "\n"
                        "body is not read");
        // Reading throws an error, sets state
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        BOOST_CHECK_EQUAL(client->GetRequest()->GetState(), Error);

        // We read up to the invalid line
        BOOST_CHECK_EQUAL(client->GetRequest()->GetHeader("Host"), "127.0.0.1");
        // Buffer was cleared, client should just be disconnected now
        BOOST_CHECK(client->GetRecvBuffer().empty());

        // Even if more data comes in, trying to read again in error state is a no-op
        client->Receive("Content-Length: 2\n\nok");
        BOOST_CHECK_EQUAL(client->GetRecvBuffer().size(), 21);
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        BOOST_CHECK_EQUAL(client->GetRecvBuffer().size(), 21);
    }
    {
        // Headers sent in batches that are below MAX_HEADERS_SIZE but the total is excessive
        std::shared_ptr<DummyClient> client{std::make_shared<DummyClient>()};
        BOOST_CHECK(!client->GetRequest());
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        BOOST_CHECK_EQUAL(client->GetRequest()->GetState(), Init);

        client->Receive("POST /huge HTTP/1.0\n");
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        BOOST_CHECK_EQUAL(client->GetRequest()->GetState(), NeedsHeaders);

        for (int i = 0; i < 410; ++i) {
            client->Receive("key:value\n");
        }
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        BOOST_CHECK_EQUAL(client->GetRequest()->GetState(), NeedsHeaders);

        for (int i = 0; i < 409; ++i) {
            client->Receive("key:value\n");
        }
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        BOOST_CHECK_EQUAL(client->GetRequest()->GetState(), NeedsHeaders);

        // We're at 819 x 10-byte headers
        // The limit is 8192, three more bytes should throw.
        client->Receive("k:\n");
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        BOOST_CHECK_EQUAL(client->GetRequest()->GetState(), Error);
    }
    {
        // Client sends chunks that are below the limit but the total is excessive
        std::shared_ptr<DummyClient> client{std::make_shared<DummyClient>()};
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        BOOST_CHECK_EQUAL(client->GetRequest()->GetState(), Init);

        client->Receive("POST /huge HTTP/1.0\n");
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        BOOST_CHECK_EQUAL(client->GetRequest()->GetState(), NeedsHeaders);

        client->Receive("Transfer-Encoding: chunked\n\n");
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        BOOST_CHECK_EQUAL(client->GetRequest()->GetState(), NeedsBody);

        // Send 16-byte chunk
        client->Receive("10\nno auto updates!\n");
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        BOOST_CHECK_EQUAL(client->GetRequest()->GetState(), NeedsBody);

        // The next chunk will be of size 32MiB - 16 + 1, below the limit
        // on its own but not if it were added to the total cumulative body so far.
        // We don't need to actually send or prepare this amount of data.
        client->Receive("1fffff1\n");
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        BOOST_CHECK_EQUAL(client->GetRequest()->GetState(), Error);
    }
    {
        // Ensure chunk trailer is parsed over state lines
        std::shared_ptr<DummyClient> client{std::make_shared<DummyClient>()};
        BOOST_CHECK(!client->GetRequest());

        // Send a 1-byte chunk then send the 0-chunk with a trailer but no terminal CRLF
        client->Receive("GET / HTTP/1.0\n"
                        "Transfer-Encoding: chunked\n"
                        "\n"
                        "1\n"
                        "x\n"
                        "0\n"
                        "Digest: sha-4=deadbeef\n");
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        BOOST_CHECK_EQUAL(client->GetRequest()->GetState(), NeedsBody);

        // Send first part of another trailer line
        client->Receive("Expires:");
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        BOOST_CHECK_EQUAL(client->GetRequest()->GetState(), NeedsBody);

        // Finish the trailer line
        client->Receive("never\n");
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        BOOST_CHECK_EQUAL(client->GetRequest()->GetState(), NeedsBody);

        // Terminate
        client->Receive("\n");
        auto req{HTTPRemoteClient::TryReadRequest(client)};
        BOOST_CHECK_EQUAL(req->GetState(), Complete);
        BOOST_CHECK_EQUAL(req->ReadBody(), "x");
    }
    {
        // Ensure chunk trailer counts towards the headers size limit
        std::shared_ptr<DummyClient> client{std::make_shared<DummyClient>()};
        BOOST_CHECK(!client->GetRequest());

        client->Receive("POST /huge HTTP/1.0\n"
                        "Transfer-Encoding: chunked\n"); //   27 bytes
        for (int i = 0; i < 816; ++i) {
            client->Receive("key:value\n");              // 8160
        }
        client->Receive("\n"                             //    1
                        "1\n"
                        "x\n"
                        "0\n");
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        BOOST_CHECK_EQUAL(client->GetRequest()->GetState(), NeedsBody);

        // We're in the trailer section with a total of 8188 bytes of headers.
        // The limit is 8192, five more bytes should throw.
        client->Receive("k:vv\n");
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        BOOST_CHECK_EQUAL(client->GetRequest()->GetState(), Error);
    }
}

BOOST_AUTO_TEST_CASE(http_should_disconnect_tests)
{
    struct Client : HTTPRemoteClient {
        Client(std::unique_ptr<Sock> socket = CreateSock(0, 0, 0))
            : HTTPRemoteClient{/*id=*/0, /*addr=*/CService(), /*socket=*/std::move(socket)} {}
        using HTTPRemoteClient::MutateRecvBuffer;
    };
    // Prevent the clock from actually progressing during this scope.
    const FakeSteadyClock clock;
    constexpr auto timeout{30s};
    const auto now{MockableSteadyClock::now()};

    {
        // Nothing to disconnect for yet.
        auto idle{std::make_shared<Client>()};
        BOOST_CHECK(!idle->ShouldDisconnect(now, timeout, /*disconnect_all=*/false));
        // A shutdown waits for a connection that is still busy, and it starts busy.
        BOOST_CHECK(!idle->ShouldDisconnect(now, timeout, /*disconnect_all=*/true));
        // Past -rpcservertimeout, which a timeout of 0 disables.
        BOOST_CHECK( idle->ShouldDisconnect(now + timeout + 1s, timeout, /*disconnect_all=*/false));
        // Timeout was disabled by user.
        BOOST_CHECK(!idle->ShouldDisconnect(now + timeout + 1s, /*rpcservertimeout=*/0s, /*disconnect_all=*/false));
    }

    {
        struct SlowSocket : ZeroSock {
            ssize_t Send(const void*, size_t len, int) const override {
                return CeilDiv(len, 2U); // Only let through half per call
            }
        private:
            [[noreturn]] SlowSocket& operator=(Sock&&) override {
                AssertUnreachable(); // Move of Sock into SlowSocket not allowed.
            }
        };

        // A request handed to a worker holds the idle timeout off until the reply is sent.
        auto busy_slow{std::make_shared<Client>(std::make_unique<SlowSocket>())};
        busy_slow->MutateRecvBuffer().append("GET / HTTP/1.0\n\n");
        {
            std::unique_ptr request{HTTPRemoteClient::TryReadRequest(busy_slow)};
            BOOST_REQUIRE(request);
            // Avoid disconnecting even if we are past the timeout, a worker is busy.
            BOOST_CHECK(!busy_slow->ShouldDisconnect(now + timeout + 1s, timeout, /*disconnect_all=*/false));
            BOOST_CHECK(!busy_slow->ShouldDisconnect(now + timeout + 1s, timeout, /*disconnect_all=*/true));
            // Worker becomes finished with the request.
            request->WriteReply(HTTP_OK);
        }
        // Don't disconnect here as WriteReply() was unable to complete the
        // optimistic send of the full response due to the SlowSocket.
        BOOST_CHECK(!busy_slow->ShouldDisconnect(now + timeout - 1s, timeout, /*disconnect_all=*/false));
        // Disconnect anyway if we are past the timeout.
        BOOST_CHECK( busy_slow->ShouldDisconnect(now + timeout + 1s, timeout, /*disconnect_all=*/false));

        // Finish sending response.
        while (busy_slow->ReadyToSend()) {
            busy_slow->MaybeSendBytesFromBuffer();
        }
        // Now we are done sending we are ready to disconnect despite being below the timeout.
        BOOST_CHECK( busy_slow->ShouldDisconnect(now + timeout - 1s, timeout, /*disconnect_all=*/false));
    }

    {
        // Allow disconnecting directly after WriteReply() when it is able to
        // complete the optimistic send of the full response due to
        // ZeroSock::Send() claiming its able to send everything.
        auto busy_fast{std::make_shared<Client>(std::make_unique<ZeroSock>())};
        busy_fast->MutateRecvBuffer().append("GET / HTTP/1.0\n\n");
        {
            std::unique_ptr request{HTTPRemoteClient::TryReadRequest(busy_fast)};
            BOOST_REQUIRE(request);
            // Worker becomes finished with the request.
            request->WriteReply(HTTP_OK);
        }
        BOOST_CHECK( busy_fast->ShouldDisconnect(now + timeout - 1s, timeout, /*disconnect_all=*/false));

        DebugLogHelper ban_idle_message{"HTTP client idle timeout", [](const std::string* s) {
            if (s) BOOST_ERROR("Should not get idle message when m_disconnect is already set.");
            return false;
        }};
        BOOST_CHECK( busy_fast->ShouldDisconnect(now + timeout + 1s, timeout, /*disconnect_all=*/false));
    }

    {
        // A keep-alive HTTP 1.1 client whose reply is out is neither flagged
        // nor idle, so the shutdown branch is the only thing that can release it.
        auto keepalive{std::make_shared<Client>(std::make_unique<ZeroSock>())};
        keepalive->MutateRecvBuffer().append("GET / HTTP/1.1\nHost: 127.0.0.1\n\n");
        {
            std::unique_ptr request{HTTPRemoteClient::TryReadRequest(keepalive)};
            BOOST_REQUIRE(request);
            request->WriteReply(HTTP_OK);
        }
        BOOST_CHECK(!keepalive->ShouldDisconnect(now, timeout + 1s, /*disconnect_all=*/false));
        BOOST_CHECK( keepalive->ShouldDisconnect(now, timeout + 1s, /*disconnect_all=*/true));
    }

    {
        // A malformed request flags the client, and that outranks the rest.
        auto bad{std::make_shared<Client>()};
        bad->MutateRecvBuffer().append("GET / HTTP/1.0\nInvalid header with no colon\n\n");
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(bad));
        BOOST_CHECK(bad->ShouldDisconnect(now, /*rpcservertimeout=*/0s, /*disconnect_all=*/false));
    }
}

BOOST_AUTO_TEST_CASE(http_request_deadline_tests)
{
    // What -rpcservertimeout would be set to.
    constexpr auto timeout{30s};
    FakeSteadyClock clock;
    const auto now{[] { return MockableSteadyClock::now(); }};

    {
        // A client trickling out a request it never finishes gets disconnected,
        // even though each read leaves it looking active.
        std::shared_ptr<DummyClient> client{std::make_shared<DummyClient>()};
        client->Receive("GET /trickle HTTP/1.1\n");
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        BOOST_CHECK(!client->ShouldDisconnect(now(), timeout, /*disconnect_all=*/false));

        // More of the request arrives shortly before the deadline. That read
        // must not push the deadline forward.
        clock += timeout - 5s;
        client->Receive("Host: 127.0.0.1\n");
        client->SetIdleSince(now());
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        BOOST_CHECK(!client->ShouldDisconnect(now(), timeout, /*disconnect_all=*/false));

        // The read left the client looking active, so only the completion
        // deadline, counted from the first read, is left to disconnect it.
        clock += 10s;
        {
            ASSERT_DEBUG_LOG("HTTP client took too long to send a complete request");
            BOOST_CHECK(client->ShouldDisconnect(now(), timeout, /*disconnect_all=*/false));
        }
    }
    {
        // The deadline is dropped as soon as the request has been parsed, so an
        // RPC that takes longer than the timeout to answer keeps its connection,
        // and so does the keep-alive client it answers.
        std::shared_ptr<DummyClient> client{std::make_shared<DummyClient>()};
        client->Receive("GET /slow HTTP/1.1\nHost: 127.0.0.1\n\n");
        {
            std::unique_ptr request{HTTPRemoteClient::TryReadRequest(client)};
            BOOST_REQUIRE(request);
            clock += timeout + 5s;
            request->WriteReply(HTTP_OK);
        }
        // The reply reset the idle timer and isn't busy any more, so only a
        // deadline left over from the request could disconnect it now.
        BOOST_CHECK(!client->ShouldDisconnect(now(), timeout, /*disconnect_all=*/false));
    }
    {
        // RestartRequestDeadline() moves the start of an armed deadline to now,
        // so the deadline becomes now + timeout. The I/O loop calls it while a
        // response goes out, which http_request_deadline_io_loop_tests covers.
        std::shared_ptr<DummyClient> client{std::make_shared<DummyClient>()};
        client->Receive("GET /partial HTTP/1.1\n");
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));

        clock += timeout + 5s;
        client->SetIdleSince(now());
        {
            ASSERT_DEBUG_LOG("HTTP client took too long to send a complete request");
            BOOST_CHECK(client->ShouldDisconnect(now(), timeout, /*disconnect_all=*/false));
        }

        client->RestartRequestDeadline();
        BOOST_CHECK(!client->ShouldDisconnect(now(), timeout, /*disconnect_all=*/false));
    }
    {
        // Restarting the deadline while no request is in progress must not arm
        // it. A keep-alive client that sends nothing is subject to the idle timer.
        std::shared_ptr<DummyClient> client{std::make_shared<DummyClient>()};
        client->RestartRequestDeadline();
        clock += timeout + 5s;
        BOOST_CHECK(client->ShouldDisconnect(now(), timeout, /*disconnect_all=*/false));
        client->SetIdleSince(now());
        BOOST_CHECK(!client->ShouldDisconnect(now(), timeout, /*disconnect_all=*/false));
    }
    {
        // -rpcservertimeout=0 disables the deadline along with the idle timeout.
        std::shared_ptr<DummyClient> client{std::make_shared<DummyClient>()};
        client->Receive("GET /trickle HTTP/1.1\n");
        BOOST_CHECK(!HTTPRemoteClient::TryReadRequest(client));
        clock += timeout + 5s;
        // Reset the idle timer so the deadline is all that could disconnect it.
        client->SetIdleSince(now());
        {
            ASSERT_DEBUG_LOG("HTTP client took too long to send a complete request");
            BOOST_CHECK(client->ShouldDisconnect(now(), timeout, /*disconnect_all=*/false));
        }
        BOOST_CHECK(!client->ShouldDisconnect(now(), 0s, /*disconnect_all=*/false));
    }
}

BOOST_AUTO_TEST_CASE(http_request_deadline_io_loop_tests)
{
    // What -rpcservertimeout would be set to.
    constexpr auto timeout{30s};
    FakeSteadyClock clock;

    /**
     * A mocked Sock derived from DynSock that lets one byte through per send
     * token the test hands out. Without a token, Send() returns a recoverable
     * error, as it would with the kernel's send buffer full. DynSock always
     * reports the socket writable, so the I/O loop keeps trying.
     */
    class GateSock : public DynSock
    {
    public:
        /**
         * Since SocketTestingSetup::ConnectClient() creates the socket and
         * returns the Pipes, we store the state to be mutated here.
         */
        struct Pipes : DynSock::Pipes {
            std::atomic<size_t> send_tokens{0};
        };

        explicit GateSock(std::shared_ptr<Pipes> pipes) : DynSock{pipes}, m_gate{std::move(pipes)} {}
        DynSock& operator=(Sock&&) override { AssertUnreachable(); }

        ssize_t Send(const void* buf, size_t len, int flags) const override
        {
            // Only the test thread adds tokens, so they can't run out between
            // the load and the subtraction.
            const size_t n{std::min(len, m_gate->send_tokens.load())};
            if (n == 0) {
                #ifdef WIN32
                WSASetLastError(WSAEWOULDBLOCK);
                #else
                errno = WSAEAGAIN;
                #endif
                return -1;
            }
            m_gate->send_tokens -= n;
            return DynSock::Send(buf, n, flags);
        }

    private:
        std::shared_ptr<Pipes> m_gate;
    };

    Mutex requests_mutex;
    std::deque<std::unique_ptr<HTTPRequest>> requests;
    HTTPServer server{[&](std::unique_ptr<HTTPRequest>&& req) {
        LOCK(requests_mutex);
        requests.push_back(std::move(req));
    }};
    server.InitHTTPAllowList();
    server.SetServerTimeout(timeout);
    CService addr_bind{Lookup("0.0.0.0", /*portDefault=*/0, /*fAllowLookup=*/false).value()};
    BOOST_REQUIRE(server.BindAndStartListening(addr_bind));
    server.StartSocketsThreads();

    // A complete request followed by the start of a second one. The second
    // request's deadline starts once the first one's reply is written.
    constexpr std::string_view data{"GET /first HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n"
                           "GET /second HTTP/1.1\r\n"};
    std::shared_ptr<GateSock::Pipes> pipes{ConnectClient<GateSock>(std::as_bytes(std::span(data)))};

    // Answer the first request with no send tokens, so the whole reply stays
    // in the send buffer and the I/O loop polls the client for writeability.
    constexpr std::string_view reply_body{"deadline\n"};
    int attempts{6000};
    while (true) {
        {
            LOCK(requests_mutex);
            if (!requests.empty()) {
                BOOST_CHECK_EQUAL(requests.front()->GetURI(), "/first");
                requests.front()->WriteReply(HTTP_OK, reply_body);
                break;
            }
        }
        std::this_thread::sleep_for(10ms);
        BOOST_REQUIRE(--attempts > 0);
    }

    // Drain the reply one byte at a time while the clock moves well past the
    // timeout. Each byte resets the idle timer, so only the deadline of the
    // second request could disconnect the client, and the I/O loop restarts
    // it on every pass that tries to send.
    std::string received;
    char buf[0x10000] = {};
    for (size_t step{0}; step < 5; ++step) {
        clock += timeout / 3;
        pipes->send_tokens += 1;
        attempts = 6000;
        while (received.size() <= step && server.GetConnectionsCount() == 1) {
            const ssize_t bytes_read{pipes->send.GetBytes(buf, sizeof(buf), 0)};
            if (bytes_read > 0) received.append(buf, bytes_read);
            std::this_thread::sleep_for(10ms);
            BOOST_REQUIRE(--attempts > 0);
        }
        BOOST_REQUIRE_EQUAL(server.GetConnectionsCount(), 1);
    }

    // Let the rest of the reply through.
    pipes->send_tokens += 0x10000;
    attempts = 6000;
    while (!received.ends_with(reply_body)) {
        const ssize_t bytes_read{pipes->send.GetBytes(buf, sizeof(buf), 0)};
        if (bytes_read > 0) received.append(buf, bytes_read);
        std::this_thread::sleep_for(10ms);
        BOOST_REQUIRE(--attempts > 0);
    }
    BOOST_CHECK(received.starts_with("HTTP/1.1 200 OK\r\n"));

    // With the reply out, nothing restarts the deadline or the idle timer any
    // more, so the client holding an unfinished request is dropped.
    clock += timeout + 1s;
    attempts = 6000;
    while (server.GetConnectionsCount() != 0) {
        std::this_thread::sleep_for(10ms);
        BOOST_REQUIRE(--attempts > 0);
    }

    // Stop the I/O loop and shutdown
    server.InterruptNet();
    // Wait for I/O loop to finish, after all connected sockets are closed
    server.JoinSocketsThreads();
    // Close all listening sockets
    server.StopListening();
}

BOOST_AUTO_TEST_CASE(http_server_socket_tests)
{
    // Hard code the timestamp for the Date header in the HTTP response
    // Wed Dec 11 00:47:09 2024 UTC
    FakeNodeClock clock{1733878029s};

    // Prepare a request handler that just stores received requests so we can examine them.
    // Mutex is required to prevent a race between this test's main thread and the server's I/O loop.
    Mutex requests_mutex;
    std::deque<std::unique_ptr<HTTPRequest>> requests;
    auto StoreRequest = [&](std::unique_ptr<HTTPRequest>&& req) {
        LOCK(requests_mutex);
        requests.push_back(std::move(req));
    };

    HTTPServer server{StoreRequest};
    server.InitHTTPAllowList();

    {
        // We can only bind to NET_IPV4 and NET_IPV6
        CService onion_address{Lookup("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaam2dqd.onion", /*portDefault=*/0, /*fAllowLookup=*/false).value()};
        auto result{server.BindAndStartListening(onion_address)};
        BOOST_REQUIRE(!result);
        BOOST_CHECK_EQUAL(result.error(), "Bind address family for aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaam2dqd.onion:0 not supported");
    }

    // This VALID address won't actually get used because we stubbed CreateSock()
    CService addr_bind{Lookup("0.0.0.0", /*portDefault=*/0, /*fAllowLookup=*/false).value()};

    // Init state
    BOOST_REQUIRE_EQUAL(server.GetListeningSocketCount(), 0);
    // Bind to mock Listening Socket
    BOOST_REQUIRE(server.BindAndStartListening(addr_bind));
    // We are bound and listening
    BOOST_REQUIRE_EQUAL(server.GetListeningSocketCount(), 1);

    // Start the I/O loop
    server.StartSocketsThreads();

    // No connections yet
    BOOST_CHECK_EQUAL(server.GetConnectionsCount(), 0);

    // Create a mock client with pre-loaded request data and add it to the local CreateSock queue.
    // Keep a handle for the mock client's send and receive pipes so we can examine
    // the data it "receives".
    // No keep-alive, so the server closes once the reply is flushed, and says so.
    DebugLogHelper find_close{"Done sending to client without keep-alive"};

    std::shared_ptr<DynSock::Pipes> mock_client_socket_pipes{ConnectClient(std::as_bytes(std::span(full_request)))};

    // Wait up to a minute to find and connect the client in the I/O loop
    int attempts{6000};
    while (server.GetConnectionsCount() < 1) {
        std::this_thread::sleep_for(10ms);
        BOOST_REQUIRE(--attempts > 0);
    }

    // Prepare a pointer to the client, we'll assign it from the request itself.
    std::shared_ptr<HTTPRemoteClient> client;

    // Wait up to a minute to read the request from the client.
    // Given that the mock client is itself a mock socket
    // with hard-coded data it should only take a fraction of that.
    attempts = 6000;
    while (true) {
        {
            LOCK(requests_mutex);
            // Connected client should have one request already from the static content.
            if (requests.size() == 1) {
                // Check the received request
                BOOST_CHECK_EQUAL(requests.front()->ReadBody(), R"({"method":"getblockcount","params":[],"id":1})""\n");
                BOOST_CHECK_EQUAL(requests.front()->GetPeer().ToStringAddrPort(), "5.5.5.5:6789");

                // Inspect the connection pointed to from the request
                client = requests.front()->GetClient();
                BOOST_REQUIRE(client);
                BOOST_CHECK_EQUAL(client->GetOrigin(), "5.5.5.5:6789");

                // Respond to request
                requests.front()->WriteReply(HTTP_OK, "874140\n");

                break;
            }
        }
        std::this_thread::sleep_for(10ms);
        BOOST_REQUIRE(--attempts > 0);
    }

    // Check the sent response from the mock client at the other end of the mock socket
    constexpr std::string_view expected_response{
        "HTTP/1.1 200 OK\r\n"
        "Date: Wed, 11 Dec 2024 00:47:09 GMT\r\n"
        "Content-Length: 7\r\n"
        "Content-Type: text/html; charset=ISO-8859-1\r\n"
        "Connection: close\r\n"
        "\r\n"
        "874140\n"};
    std::string actual;
    actual.reserve(expected_response.length());
    // Wait up to one minute for all the bytes to appear in the "send" pipe.
    char buf[0x10000] = {};
    attempts = 6000;
    while (attempts > 0)
    {
        ssize_t bytes_read = mock_client_socket_pipes->send.GetBytes(buf, sizeof(buf), 0);
        if (bytes_read > 0) {
            actual.append(buf, bytes_read);
            if (actual.length() >= expected_response.length()) {
                break;
            }
        }
        std::this_thread::sleep_for(10ms);
        --attempts;
    }
    BOOST_CHECK_EQUAL(actual, expected_response);

    // Wait up to one minute for connection to be automatically closed, because
    // keep-alive was not set by the client and we are done responding to their request.
    attempts = 6000;
    while (server.GetConnectionsCount() != 0) {
        std::this_thread::sleep_for(10ms);
        BOOST_REQUIRE(--attempts > 0);
    }

    // Stop the I/O loop and shutdown
    server.InterruptNet();
    // Wait for I/O loop to finish, after all connected sockets are closed
    server.JoinSocketsThreads();
    // Close all listening sockets
    server.StopListening();
}

BOOST_AUTO_TEST_CASE(http_socket_error_tests)
{
    // Create a tiny threadpool for the HTTPRequest handler
    ThreadPool workers("http");
    workers.Start(1);

    // Hard-code the server's request handler to respond to each request with
    // an incremented block count. Handle the replies in the worker thread.
    std::atomic<int> height{0};
    HTTPServer server{[&](std::shared_ptr<HTTPRequest> req) {
        auto item = [req, &height]() {
            const int h = height.fetch_add(1);
            req->WriteReply(HTTP_OK, strprintf("height: %d\n", h));
        };
        // Can't call BOOST_REQUIRE from worker thread
        Assert(workers.Submit(std::move(item)));
    }};
    server.InitHTTPAllowList();

    // All replies will be the same size
    static constexpr std::size_t reply_length = std::string_view{
        "HTTP/1.1 200 OK\r\n"
        "Date: Thu, 01 Jan 2026 00:00:00 GMT\r\n"           // All RFC1123 dates are 29 characters
        "Content-Length: 10\r\n"
        "Content-Type: text/html; charset=ISO-8859-1\r\n"
        "\r\n"
        "height: 0\n"
    }.size();

    /**
     * A mocked Sock derived from DynSock whose Send() only succeeds when there is more than
     * one reply being sent (send buffer length > reply_length). Otherwise it returns
     * a recoverable error (WSAEAGAIN).
     *
     * After it sends successfully once, it continues to always succeed.
     *
     * Useful for testing "try again" logic around non-blocking socket Send() failures.
     */
    class ErrorSock : public DynSock
    {
    public:
        explicit ErrorSock(std::shared_ptr<Pipes> pipes) : DynSock{std::move(pipes)} {}
        [[noreturn]] DynSock& operator=(Sock&&) override { AssertUnreachable(); }

        ssize_t Send(const void* buf, size_t len, int flags) const override
        {
            if (len <= reply_length && !m_have_sent) {
                #ifdef WIN32
                WSASetLastError(WSAEWOULDBLOCK);
                #else
                errno = WSAEAGAIN;
                #endif
                return -1;
            } else {
                m_have_sent = true;
                return DynSock::Send(buf, len, flags);
            }
        }

        mutable bool m_have_sent{false};
    };

    // Simpler server startup than the last test
    CService addr_bind{Lookup("0.0.0.0", /*portDefault=*/0, /*fAllowLookup=*/false).value()};
    BOOST_REQUIRE(server.BindAndStartListening(addr_bind));
    server.StartSocketsThreads();

    // Prepare initial requests
    int num_requests = 2;
    // Use keep-alive so the server holds the connection open for all requests.
    std::string keepalive_request{full_request};
    keepalive_request.replace(keepalive_request.find("Connection: close"), 17, "Connection: keep-alive");
    // Combine all requests so they are read from the socket on a single iteration of the I/O loop
    std::string all_requests;
    for (int i = 0; i < num_requests; i++) {
        all_requests += keepalive_request;
    }

    // Watch the log messages to ensure that the first two replies were sent
    // together. This indicates the non-optimistic send path was used
    // because a reply was already sitting in the send buffer when a second reply
    // was added.
    DebugLogHelper find_two_replies{strprintf("Sent %d bytes to client", reply_length * 2),
                                    [&](const std::string* s) {
                                        return true;
                                    }};
    // Last reply should be sent on its own by optimistic send path, because
    // the send buffer was empty when the reply was written.
    DebugLogHelper find_one_reply{strprintf("Sent %d bytes to client", reply_length),
                                  [&](const std::string* s) {
                                      return true;
                                   }};

    // Connect the ErrorSock as mock client with the preloaded data and get a handle on the I/O pipes
    std::shared_ptr<ErrorSock::Pipes> mock_client_socket_pipes{
        ConnectClient<ErrorSock>(std::as_bytes(std::span(all_requests)))
    };

    // Wait up to one minute for the last reply from the server
    std::string actual;
    char buf[0x10000] = {};
    int attempts = 6000;
    while (attempts > 0)
    {
        ssize_t bytes_read = mock_client_socket_pipes->send.GetBytes(buf, sizeof(buf), 0);
        if (bytes_read > 0) {
            actual.append(buf, bytes_read);
            if (actual.find(strprintf("height: %d", num_requests - 1)) != std::string::npos) {
                break;
            }
        }
        std::this_thread::sleep_for(10ms);
        --attempts;
    }

    // Send the third request.
    // If there was a race between WriteReply() in the worker thread setting m_send_ready=true
    // and SocketHandlerConnected() in the I/O thread flushing the send buffer,
    // then the socket would be stuck in write mode with nothing to write,
    // the server would never read from the socket, and this request would time out.
    // Wait a second to ensure both the worker thread and I/O thread are idle.
    // If we send the next request too soon it might get accepted by the server before
    // it gets wedged shut.
    std::this_thread::sleep_for(1000ms);
    mock_client_socket_pipes->recv.PushBytes(keepalive_request.data(), keepalive_request.size());
    num_requests++;

    // Wait up to one minute for reply
    attempts = 6000;
    while (attempts > 0)
    {
        ssize_t bytes_read = mock_client_socket_pipes->send.GetBytes(buf, sizeof(buf), 0);
        if (bytes_read > 0) {
            actual.append(buf, bytes_read);
            if (actual.find(strprintf("height: %d", num_requests - 1)) != std::string::npos) {
                break;
            }
        }
        std::this_thread::sleep_for(10ms);
        --attempts;
    }

    // All replies were received
    for (int i = 0; i < num_requests; i++) {
        BOOST_REQUIRE(actual.find(strprintf("height: %d", i)) != std::string::npos);
    }

    // Close the keep-alive connection
    server.DisconnectAllClients();

    workers.Stop();

    server.InterruptNet();
    server.JoinSocketsThreads();
    server.StopListening();
}

BOOST_AUTO_TEST_CASE(http_pipelined_keepalive_close_tests)
{
    // Regression test: HTTPRemoteClient::Send() must update m_keep_alive in the
    // same critical section that appends the reply to the send buffer.
    //
    // A client pipelines a keep-alive request followed by a "Connection: close"
    // request. While the first reply is still sitting in the send buffer (the
    // socket is not accepting data yet), the second request is dispatched to a
    // worker. If the worker cleared m_keep_alive before taking m_send_mutex,
    // the I/O thread could drain the first reply in between, observe an empty
    // buffer with keep_alive=false and flag the client for disconnection,
    // dropping the second reply.
    //
    // The mock socket below reproduces that interleaving deterministically:
    //  - Phase 1: Send() fails with EAGAIN until the second request has been
    //    dispatched, so the first reply stays in the send buffer.
    //  - Phase 2: the next Send() is made by the I/O thread while it holds
    //    m_send_mutex. It signals the worker to write its reply, waits long
    //    enough for the worker to reach HTTPRemoteClient::Send() (and, before
    //    the fix, clear m_keep_alive), and only then flushes the first reply.
    //  - Phase 3: Send() fails with EAGAIN again until the test releases it, so
    //    the second reply cannot be flushed by the worker's optimistic send and
    //    is only delivered if the I/O loop keeps the connection open.
    //
    // The state is shared between the test, the request handler and the mock
    // socket. It is static since SocketTestingSetup::ConnectClient<T>() doesn't
    // allow for additional socket ctor args.
    static std::atomic_bool second_request_dispatched;
    static std::atomic_bool io_thread_in_send;
    static std::atomic_bool allow_second_reply;
    second_request_dispatched = false;
    io_thread_in_send = false;
    allow_second_reply = false;

    class RaceSock : public DynSock
    {
    public:
        explicit RaceSock(std::shared_ptr<Pipes> pipes) : DynSock{std::move(pipes)} {}
        DynSock& operator=(Sock&&) override { assert(false); return *this; }

        ssize_t Send(const void* buf, size_t len, int flags) const override
        {
            if (!second_request_dispatched || (m_flushed_first_reply && !allow_second_reply)) {
                // Phase 1 and 3: refuse to send, the caller will retry later.
                #ifdef WIN32
                WSASetLastError(WSAEWOULDBLOCK);
                #else
                errno = WSAEAGAIN;
                #endif
                return -1;
            }
            if (!m_flushed_first_reply) {
                // Phase 2: only the I/O thread can get here because the worker
                // handling the second request waits for io_thread_in_send before
                // writing its reply. Let it proceed and give it time to reach
                // HTTPRemoteClient::Send() while we are still holding m_send_mutex.
                io_thread_in_send = true;
                std::this_thread::sleep_for(200ms);
                m_flushed_first_reply = true;
            }
            return DynSock::Send(buf, len, flags);
        }

        mutable bool m_flushed_first_reply{false};
    };

    // Single worker so the two requests are handled in order.
    ThreadPool workers("http");
    workers.Start(1);

    std::atomic<int> request_count{0};
    HTTPServer server{[&](std::shared_ptr<HTTPRequest> req) {
        const int index{request_count.fetch_add(1)};
        auto item = [req, index]() {
            if (index == 1) {
                second_request_dispatched = true;
                // Wait until the I/O thread is inside Send() holding m_send_mutex.
                while (!io_thread_in_send) std::this_thread::sleep_for(1ms);
            }
            req->WriteReply(HTTP_OK, strprintf("reply %d\n", index));
        };
        // Can't call BOOST_REQUIRE from worker thread
        Assert(workers.Submit(std::move(item)));
    }};
    server.InitHTTPAllowList();

    CService addr_bind{Lookup("0.0.0.0", /*portDefault=*/0, /*fAllowLookup=*/false).value()};
    BOOST_REQUIRE(server.BindAndStartListening(addr_bind));
    server.StartSocketsThreads();

    // First request keeps the connection alive, second request (full_request) asks to close it.
    std::string keepalive_request{full_request};
    keepalive_request.replace(keepalive_request.find("Connection: close"), 17, "Connection: keep-alive");
    const std::string all_requests{keepalive_request + std::string{full_request}};

    std::shared_ptr<RaceSock::Pipes> mock_client_socket_pipes{
        ConnectClient<RaceSock>(std::as_bytes(std::span(all_requests)))
    };

    // Collect everything the server sends to the mock client and wait for a given reply.
    std::string actual;
    auto WaitForReply = [&](const std::string& reply) {
        char buf[0x10000];
        int attempts{6000};
        while (attempts-- > 0) {
            const ssize_t bytes_read{mock_client_socket_pipes->send.GetBytes(buf, sizeof(buf), 0)};
            if (bytes_read > 0) actual.append(buf, bytes_read);
            if (actual.find(reply) != std::string::npos) return true;
            std::this_thread::sleep_for(10ms);
        }
        return false;
    };

    // The first reply is flushed by the I/O thread in phase 2.
    BOOST_REQUIRE(WaitForReply("reply 0\n"));
    // The second reply is held back by the mock socket in phase 3.
    BOOST_CHECK(actual.find("reply 1\n") == std::string::npos);

    // Give the I/O loop plenty of time to act on a wrongly set disconnect flag.
    // With the bug, the client has been disconnected at this point and the
    // second reply, still sitting in the send buffer, is lost.
    std::this_thread::sleep_for(500ms);
    BOOST_REQUIRE_EQUAL(server.GetConnectionsCount(), 1);

    // Let the socket accept data again: the I/O loop must still be retrying
    // the send and deliver the second reply.
    allow_second_reply = true;
    BOOST_REQUIRE(WaitForReply("reply 1\n"));

    // The second request asked for "Connection: close", so once its reply has
    // been sent the server disconnects the client.
    int attempts{6000};
    while (server.GetConnectionsCount() != 0) {
        std::this_thread::sleep_for(10ms);
        BOOST_REQUIRE(--attempts > 0);
    }

    workers.Stop();

    server.InterruptNet();
    server.JoinSocketsThreads();
    server.StopListening();
}

BOOST_AUTO_TEST_CASE(http_server_rejects_disallowed_client_before_read)
{
    // DynSock reports accepted connections as coming from 5.5.5.5.
    gArgs.ForceSetArg("-rpcallowip", "4.4.4.4");

    std::atomic_bool request_dispatched{false};
    HTTPServer server{[&request_dispatched](std::unique_ptr<HTTPRequest>&&) {
        request_dispatched = true;
    }};
    BOOST_REQUIRE(server.InitHTTPAllowList());

    CService addr_bind{Lookup("0.0.0.0", /*portDefault=*/0, /*fAllowLookup=*/false).value()};
    BOOST_REQUIRE(server.BindAndStartListening(addr_bind));
    server.StartSocketsThreads();

    // Queue a complete request; the server should never read from it.
    std::shared_ptr<DynSock::Pipes> client_pipes{
        ConnectClient(std::as_bytes(std::span(full_request)))};

    // Wait for the socket to close with an EOF (bytes_read == 0)
    // 'bytes_read > 0' means the server replied to the prohibited client
    // 'bytes_read < 0' is an error, expected until the connection is fully processed by the I/O loop
    ssize_t bytes_read{};
    char buf[0x10000]{};
    for (int attempts{0}; attempts != 1'000; ++attempts) {
        bytes_read = client_pipes->send.GetBytes(&buf, sizeof(buf), MSG_PEEK);
        if (bytes_read >= 0) break;
        std::this_thread::sleep_for(10ms);
    }

    BOOST_CHECK_EQUAL(bytes_read, 0);
    BOOST_CHECK(!request_dispatched);
    BOOST_CHECK_EQUAL(server.GetConnectionsCount(), 0);

    server.InterruptNet();
    server.JoinSocketsThreads();
    server.StopListening();

    // 'recv' buffer still holds the client's request untouched which
    // proves the server never called Recv()
    const ssize_t recv_bytes{client_pipes->recv.GetBytes(&buf, sizeof(buf))};
    BOOST_REQUIRE_EQUAL(recv_bytes, static_cast<ssize_t>(full_request.size()));
    BOOST_CHECK_EQUAL(std::string_view(buf, recv_bytes), full_request);
}

BOOST_AUTO_TEST_SUITE_END()
