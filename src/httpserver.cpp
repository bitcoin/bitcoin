// Copyright (c) 2015-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <bitcoin-build-config.h>

#include <httpserver.h>

#include <chainparamsbase.h>
#include <common/args.h>
#include <common/messages.h>
#include <common/url.h>
#include <compat/compat.h>
#include <logging.h>
#include <netbase.h>
#include <node/interface_ui.h>
#include <rpc/protocol.h>
#include <span.h>
#include <sync.h>
#include <util/check.h>
#include <util/signalinterrupt.h>
#include <util/sock.h>
#include <util/strencodings.h>
#include <util/thread.h>
#include <util/threadnames.h>
#include <util/threadpool.h>
#include <util/time.h>
#include <util/translation.h>

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#include <sys/types.h>
#include <sys/stat.h>

//! The set of sockets cannot be modified while waiting, so
//! the sleep time needs to be small to avoid new sockets stalling.
static constexpr auto SELECT_TIMEOUT{50ms};

//! Explicit alias for setting socket option methods.
static constexpr int SOCKET_OPTION_TRUE{1};

using common::InvalidPortErrMsg;
using util::LineReader;
using namespace bitcoin_http;

struct HTTPPathHandler
{
    HTTPPathHandler(std::string _prefix, bool _exactMatch, HTTPRequestHandler _handler):
        prefix(_prefix), exactMatch(_exactMatch), handler(_handler)
    {
    }
    std::string prefix;
    bool exactMatch;
    HTTPRequestHandler handler;
};

/** HTTP module state */

static std::unique_ptr<HTTPServer> g_http_server{nullptr};
//! Handlers for (sub)paths
static GlobalMutex g_httppathhandlers_mutex;
static std::vector<HTTPPathHandler> pathHandlers GUARDED_BY(g_httppathhandlers_mutex);
/// \anchor http_pool
//! Http thread pool - future: encapsulate in HttpContext
static ThreadPool g_threadpool_http("http");
static int g_max_queue_depth{100};

/** Check if a network address is allowed to access the HTTP server */
bool HTTPServer::ClientAllowed(const CNetAddr& netaddr) const
{
    if (!netaddr.IsValid())
        return false;
    for(const CSubNet& subnet : m_allow_subnets)
        if (subnet.Match(netaddr))
            return true;
    return false;
}

/** Initialize ACL list for HTTP server */
bool HTTPServer::InitHTTPAllowList()
{
    // Must be run before StartSocketsThreads() because ThreadSocketHandler()
    // will check m_allow_subnets from the I/O thread.
    Assume(!m_thread_socket_handler.joinable());

    m_allow_subnets.clear();
    m_allow_subnets.emplace_back(LookupHost("127.0.0.1", false).value(), 8);  // always allow IPv4 local subnet
    m_allow_subnets.emplace_back(LookupHost("::1", false).value());  // always allow IPv6 localhost
    for (const std::string& strAllow : gArgs.GetArgs("-rpcallowip")) {
        const CSubNet subnet{LookupSubNet(strAllow)};
        if (!subnet.IsValid()) {
            uiInterface.ThreadSafeMessageBox(
                Untranslated(strprintf("Invalid -rpcallowip subnet specification: %s. Valid values are a single IP (e.g. 1.2.3.4), a network/netmask (e.g. 1.2.3.4/255.255.255.0), a network/CIDR (e.g. 1.2.3.4/24), all ipv4 (0.0.0.0/0), or all ipv6 (::/0). RFC4193 is allowed only if -cjdnsreachable=0.", strAllow)),
                CClientUIInterface::MSG_ERROR);
            return false;
        }
        m_allow_subnets.push_back(subnet);
    }
    std::string strAllowed;
    for (const CSubNet& subnet : m_allow_subnets)
        strAllowed += subnet.ToString() + " ";
    LogDebug(BCLog::HTTP, "Allowing HTTP connections from: %s\n", strAllowed);
    return true;
}

/** HTTP request method as string - use for logging only */
std::string_view RequestMethodString(HTTPRequestMethod m)
{
    switch (m) {
    using enum HTTPRequestMethod;
    case GET: return "GET";
    case POST: return "POST";
    case HEAD: return "HEAD";
    case PUT: return "PUT";
    case UNKNOWN: return "unknown";
    } // no default case, so the compiler can warn about missing cases
    AssertUnreachable();
}

static void WriteNoStoreErrorReply(HTTPRequest& req, HTTPStatusCode status, std::string_view reply = {})
{
    req.WriteHeader("Cache-Control", "no-store");
    req.WriteReply(status, reply);
}

static void MaybeDispatchRequestToWorker(std::shared_ptr<HTTPRequest> hreq)
{
    // Early reject unknown HTTP methods
    if (hreq->GetRequestMethod() == HTTPRequestMethod::UNKNOWN) {
        LogDebug(BCLog::HTTP, "HTTP request from %s rejected: Unknown HTTP request method\n",
                 hreq->GetPeer().ToStringAddrPort());
        WriteNoStoreErrorReply(*hreq, HTTP_BAD_METHOD);
        return;
    }

    // Find registered handler for prefix
    std::string strURI = hreq->GetURI();
    std::string path;
    LOCK(g_httppathhandlers_mutex);
    std::vector<HTTPPathHandler>::const_iterator i = pathHandlers.begin();
    std::vector<HTTPPathHandler>::const_iterator iend = pathHandlers.end();
    for (; i != iend; ++i) {
        bool match = false;
        if (i->exactMatch)
            match = (strURI == i->prefix);
        else
            match = strURI.starts_with(i->prefix);
        if (match) {
            path = strURI.substr(i->prefix.size());
            break;
        }
    }

    // Dispatch to worker thread
    if (i != iend) {
        if (static_cast<int>(g_threadpool_http.WorkQueueSize()) >= g_max_queue_depth) {
            LogWarning("Request rejected because http work queue depth exceeded, it can be increased with the -rpcworkqueue= setting");
            WriteNoStoreErrorReply(*hreq, HTTP_SERVICE_UNAVAILABLE, "Work queue depth exceeded");
            return;
        }

        auto item = [req = hreq, in_path = std::move(path), fn = i->handler]() {
            std::string err_msg;
            try {
                fn(req.get(), in_path);
                return;
            } catch (const std::exception& e) {
                LogWarning("Unexpected error while processing request for '%s'. Error msg: '%s'", req->GetURI(), e.what());
                err_msg = e.what();
            } catch (...) {
                LogWarning("Unknown error while processing request for '%s'", req->GetURI());
                err_msg = "unknown error";
            }
            // Reply so the client doesn't hang waiting for the response.
            req->WriteHeader("Connection", "close");
            // TODO: Implement specific error formatting for the REST and JSON-RPC servers responses.
            WriteNoStoreErrorReply(*req, HTTP_INTERNAL_SERVER_ERROR, err_msg);
        };

        if (auto res = g_threadpool_http.Submit(std::move(item)); !res.has_value()) {
            Assume(hreq.use_count() == 1); // ensure request will be deleted
            // Both SubmitError::Inactive and SubmitError::Interrupted mean shutdown
            LogWarning("HTTP request rejected during server shutdown: '%s'", SubmitErrorString(res.error()));
            WriteNoStoreErrorReply(*hreq, HTTP_SERVICE_UNAVAILABLE, "Request rejected during server shutdown");
            return;
        }
    } else {
        WriteNoStoreErrorReply(*hreq, HTTP_NOT_FOUND);
    }
}

static void RejectRequest(std::unique_ptr<HTTPRequest> hreq)
{
    LogDebug(BCLog::HTTP, "Rejecting request while shutting down");
    WriteNoStoreErrorReply(*hreq, HTTP_SERVICE_UNAVAILABLE);
}

static std::vector<std::pair<std::string, uint16_t>> GetBindAddresses()
{
    uint16_t http_port{static_cast<uint16_t>(gArgs.GetIntArg("-rpcport", BaseParams().RPCPort()))};
    std::vector<std::pair<std::string, uint16_t>> endpoints;

    // Determine what addresses to bind to
    // To prevent misconfiguration and accidental exposure of the RPC
    // interface, require -rpcallowip and -rpcbind to both be specified
    // together. If either is missing, ignore both values, bind to localhost
    // instead, and log warnings.
    if (gArgs.GetArgs("-rpcallowip").empty() || gArgs.GetArgs("-rpcbind").empty()) { // Default to loopback if not allowing external IPs
        endpoints.emplace_back("::1", http_port);
        endpoints.emplace_back("127.0.0.1", http_port);
        if (!gArgs.GetArgs("-rpcallowip").empty()) {
            LogWarning("Option -rpcallowip was specified without -rpcbind; this doesn't usually make sense");
        }
        if (!gArgs.GetArgs("-rpcbind").empty()) {
            LogWarning("Option -rpcbind was ignored because -rpcallowip was not specified, refusing to allow everyone to connect");
        }
    } else { // Specific bind addresses
        for (const std::string& strRPCBind : gArgs.GetArgs("-rpcbind")) {
            uint16_t port{http_port};
            std::string host;
            if (!SplitHostPort(strRPCBind, port, host)) {
                LogError("%s\n", InvalidPortErrMsg("-rpcbind", strRPCBind).original);
                return {}; // empty
            }
            endpoints.emplace_back(host, port);
        }
    }
    return endpoints;
}

void RegisterHTTPHandler(const std::string &prefix, bool exactMatch, const HTTPRequestHandler &handler)
{
    LogDebug(BCLog::HTTP, "Registering HTTP handler for %s (exactmatch %d)\n", prefix, exactMatch);
    LOCK(g_httppathhandlers_mutex);
    pathHandlers.emplace_back(prefix, exactMatch, handler);
}

void UnregisterHTTPHandler(const std::string &prefix, bool exactMatch)
{
    LOCK(g_httppathhandlers_mutex);
    std::vector<HTTPPathHandler>::iterator i = pathHandlers.begin();
    std::vector<HTTPPathHandler>::iterator iend = pathHandlers.end();
    for (; i != iend; ++i)
        if (i->prefix == prefix && i->exactMatch == exactMatch)
            break;
    if (i != iend)
    {
        LogDebug(BCLog::HTTP, "Unregistering HTTP handler for %s (exactmatch %d)\n", prefix, exactMatch);
        pathHandlers.erase(i);
    }
}

using util::Split;

std::optional<std::string> HTTPHeaders::FindFirst(const std::string_view key) const
{
    for (const auto& item : m_headers) {
        if (CaseInsensitiveEqual(key, item.first)) {
            return item.second;
        }
    }
    return std::nullopt;
}

std::vector<std::string_view> HTTPHeaders::FindAll(const std::string_view key) const
{
    std::vector<std::string_view> ret;
    for (const auto& item : m_headers) {
        if (CaseInsensitiveEqual(key, item.first)) {
            ret.push_back(item.second);
        }
    }
    return ret;
}

void HTTPHeaders::Write(std::string&& key, std::string&& value)
{
    m_headers.emplace_back(std::move(key), std::move(value));
}

void HTTPHeaders::RemoveAll(std::string_view key)
{
    std::erase_if(m_headers, [key] (auto& pair) {
        return CaseInsensitiveEqual(key, pair.first);
    });
}

bool HTTPHeaders::Read(util::LineReader& reader, bool write)
{
    // Headers https://httpwg.org/specs/rfc9110.html#rfc.section.6.3
    // A sequence of Field Lines https://httpwg.org/specs/rfc9110.html#rfc.section.5.2
    size_t start{reader.Consumed()};
    while (auto maybe_line = reader.ReadLine()) {
        if (reader.Consumed() - start + m_consumed > MAX_HEADERS_SIZE) throw std::runtime_error("HTTP headers exceed size limit");

        const std::string_view& line = *maybe_line;

        // An empty line indicates end of the headers section https://www.rfc-editor.org/rfc/rfc2616#section-4
        if (line.empty()) {
            // Ensure all headers are accounted for in case there is a chunked trailer
            m_consumed += reader.Consumed() - start;
            return true;
        }

        // "Field values containing CR, LF, or NUL characters are invalid and dangerous"
        // https://httpwg.org/specs/rfc9110.html#rfc.section.5.5
        // A sender MUST NOT generate a bare CR (a CR character not immediately followed by LF)
        // within any protocol elements other than the content.
        // A recipient of such a bare CR MUST consider that element to be invalid...
        // https://httpwg.org/specs/rfc9112.html#rfc.section.2.2
        if (line.find_first_of("\r\n\0", 0, 3) != std::string_view::npos) throw std::runtime_error("Header contains invalid character");

        // Header line must have at least one ":"
        // keys are not allowed to have delimiters like ":" but values are
        // https://httpwg.org/specs/rfc9110.html#rfc.section.5.6.2
        const size_t pos{line.find(':')};
        if (pos == std::string_view::npos) throw std::runtime_error("HTTP header missing colon (:)");

        // Whitespace is strictly not allowed in the field-name (key)
        // https://www.rfc-editor.org/rfc/rfc9110.html#section-5.6.2
        std::string_view key = line.substr(0, pos);
        if (key.find_first_of(" \t\n\r\f\v") != std::string_view::npos) throw std::runtime_error("Invalid header field-name contains whitespace");
        // Whitespace is optional in the value and can be trimmed
        std::string value = util::TrimString(std::string_view(line).substr(pos + 1));

        // Header keys are Field Names: https://httpwg.org/specs/rfc9110.html#fields.names
        // which consist of "tokens": https://httpwg.org/specs/rfc9110.html#rfc.section.5.6.2
        // that can not be empty.
        if (key.empty()) throw std::runtime_error("Empty HTTP header name");

        if (write) {
            Write(std::string(key), std::move(value));
        }
    }

    // We have not received all the request headers yet.
    // Keep track of how much data we have already consumed to enforce
    // the total limit over multiple read operations.
    m_consumed += reader.Consumed() - start;

    return false;
}

std::string HTTPHeaders::Stringify() const
{
    std::string out;
    for (const auto& [key, value] : m_headers) {
        out += key + ": " + value + "\r\n";
    }

    // Headers are terminated by an empty line
    out += "\r\n";

    return out;
}

std::string HTTPResponse::StringifyHeaders() const
{
    return strprintf("HTTP/%d.%d %d %s\r\n%s",
                     version.major,
                     version.minor,
                     status,
                     HTTPStatusReasonString(status),
                     headers.Stringify());
}

bool HTTPRequest::LoadControlData(LineReader& reader)
{
    auto maybe_line = reader.ReadLine();
    if (!maybe_line) return false;
    const std::string_view& request_line = *maybe_line;

    // Request Line aka Control Data https://httpwg.org/specs/rfc9110.html#rfc.section.6.2
    // Three words separated by spaces, terminated by \n or \r\n
    if (request_line.length() < MIN_REQUEST_LINE_LENGTH) throw std::runtime_error("HTTP request line too short");

    // NUL is not a valid tchar and would silently truncate
    // C-string-based parsers rather than being rejected as malformed.
    // tchar: https://www.rfc-editor.org/info/rfc7230/#section-3.2.6
    if (request_line.find('\0') != std::string_view::npos) throw std::runtime_error("Invalid request line contains NUL");

    const std::vector<std::string_view> parts{Split<std::string_view>(request_line, " ")};
    if (parts.size() != 3) throw std::runtime_error("HTTP request line malformed");

    if (parts[0] == "GET") {
        m_method = HTTPRequestMethod::GET;
    } else if (parts[0] == "POST") {
        m_method = HTTPRequestMethod::POST;
    } else if (parts[0] == "HEAD") {
        m_method = HTTPRequestMethod::HEAD;
    } else if (parts[0] == "PUT") {
        m_method = HTTPRequestMethod::PUT;
    } else {
        m_method = HTTPRequestMethod::UNKNOWN;
    }

    m_target = parts[1];

    if (parts[2].rfind("HTTP/") != 0) throw std::runtime_error("HTTP request line malformed");

    // Version is exactly two decimal digits separated by a decimal point
    // https://httpwg.org/specs/rfc9110.html#rfc.section.2.5
    const std::vector<std::string_view> version_parts{Split<std::string_view>(parts[2].substr(5), ".")};
    if (version_parts.size() != 2) throw std::runtime_error("HTTP request line malformed");
    if (version_parts[0].size() != 1 || version_parts[1].size() != 1) throw std::runtime_error("HTTP bad version");
    auto major = ToIntegral<uint8_t>(version_parts[0]);
    auto minor = ToIntegral<uint8_t>(version_parts[1]);
    if (!major || !minor || major != 1 || minor > 9) throw std::runtime_error("HTTP bad version");
    m_version.major = major.value();
    m_version.minor = minor.value();

    return true;
}

bool HTTPRequest::LoadHeaders(LineReader& reader)
{
    return m_headers.Read(reader);
}

bool HTTPRequest::LoadBody(LineReader& reader)
{
    // https://httpwg.org/specs/rfc9112.html#message.body
    auto transfer_encoding_header = m_headers.FindFirst("Transfer-Encoding");
    if (transfer_encoding_header && ToLower(transfer_encoding_header.value()) == "chunked") {
        // Transfer-Encoding: https://datatracker.ietf.org/doc/html/rfc7230.html#section-3.3.1
        // Chunked Transfer Coding: https://datatracker.ietf.org/doc/html/rfc7230.html#section-4.1
        // see evhttp_handle_chunked_read() in libevent http.c
        while (reader.Remaining() > 0) {
            if (!m_chunk_size) {
                auto maybe_chunk_size = reader.ReadLine();
                if (!maybe_chunk_size) return false;

                // Allow (but ignore) Chunk Extensions
                // See https://www.rfc-editor.org/rfc/rfc9112.html#name-chunk-extensions
                std::string_view chunk_size_noext{maybe_chunk_size.value()};
                const auto semicolon_pos = chunk_size_noext.find(';');
                if (semicolon_pos != chunk_size_noext.npos) {
                    chunk_size_noext.remove_suffix(chunk_size_noext.size() - semicolon_pos);
                }

                m_chunk_size = ToIntegral<uint64_t>(util::TrimStringView(chunk_size_noext), /*base=*/16);
                if (!m_chunk_size) throw std::runtime_error("Cannot parse chunk length value");

                if ((m_body.size() > MAX_BODY_SIZE) ||
                    (*m_chunk_size > MAX_BODY_SIZE - m_body.size()))
                    throw ContentTooLargeError("Chunk will exceed max body size");
            }

            // We either just read the chunk size, or we have it saved
            // from a prior I/O loop iteration
            Assume(m_chunk_size);

            // Last chunk has size 0
            if (*m_chunk_size == 0) {
                // Validate Chunked Trailer section, which is used for
                // additional headers sent at the end of the message.
                // Data consumed here is counted towards MAX_HEADERS_SIZE
                // along with the headers we read in the beginning of the request.
                // At this time we ignore and drop these data after validating.
                // See https://httpwg.org/specs/rfc9112.html#rfc.section.7.1.2
                return m_headers.Read(reader, /*write=*/false);
            }

            // We have not read the entire chunk from the buffer yet
            if (m_chunk_read < *m_chunk_size) {
                // Get what we can from the buffer
                const uint64_t chunk_need{*m_chunk_size - m_chunk_read};
                const uint64_t buffer_has{std::min(chunk_need, static_cast<uint64_t>(reader.Remaining()))};

                // Pack [partial] chunk onto body and update state
                m_body += reader.ReadLength(buffer_has);
                m_chunk_read += buffer_has;
            }

            // Even though every chunk size is explicitly declared,
            // they are still terminated by a CRLF we don't need,
            // just consume it here.
            if (m_chunk_read == *m_chunk_size) {
                auto crlf = reader.ReadLine();
                if (!crlf) {
                    // CRLF not found before end of buffer: it has not been received by our socket yet.
                    return false;
                }
                // CRLF was found but there was unexpected data after the chunk_sized chunk
                if (!crlf.value().empty()) throw std::runtime_error("Improperly terminated chunk");

                // Clear state for next chunk
                m_chunk_size.reset();
                m_chunk_read = 0;
            }
        }

        // We read all the chunks but never got the last chunk, wait for client to send more
        return false;
    } else {
        // No Content-length or Transfer-Encoding header means no body, see libevent evhttp_get_body()
        auto content_length_values{m_headers.FindAll("Content-Length")};
        if (content_length_values.empty()) return true;

        // Duplicate Content-Length headers are allowed only if they all have the same value
        // https://www.rfc-editor.org/rfc/rfc7230#section-3.3.3
        const auto& first_content_length_value{content_length_values[0]};
        for (size_t i = 1; i < content_length_values.size(); ++i) {
            if (content_length_values[i] != first_content_length_value) throw std::runtime_error("Differing Content-Length values");
        }

        const auto content_length{ToIntegral<uint64_t>(first_content_length_value)};
        if (!content_length) throw std::runtime_error("Cannot parse Content-Length value");

        if (*content_length > MAX_BODY_SIZE) throw ContentTooLargeError("Max body size exceeded");

        // A large body may arrive over multiple I/O loop iterations. Copy
        // whatever the buffer has now; m_body's size tracks our progress.
        const uint64_t body_need{*content_length - m_body.size()};
        const uint64_t buffer_has{std::min(body_need, static_cast<uint64_t>(reader.Remaining()))};

        // Pack [partial] body on and update state
        m_body += reader.ReadLength(buffer_has);

        return m_body.size() == *content_length;
    }
}

void HTTPRequest::WriteReply(HTTPStatusCode status, std::span<const std::byte> reply_body)
{
    HTTPResponse res;

    // Some response headers are determined in advance and stored in the request
    res.headers = std::move(m_response_headers);

    // Response version matches request version
    res.version = m_version;

    // Add response code
    res.status = status;

    // See libevent evhttp_response_needs_body()
    // Response headers are different if no body is needed
    bool needs_body{status != HTTP_NO_CONTENT && (status < 100 || status >= 200)};
    bool needs_content_length{false};

    bool keep_alive{false};

    // See libevent evhttp_make_header_response()
    // Expected response headers depend on protocol version
    if (m_version.major == 1) {
        // HTTP/1.0
        if (m_version.minor == 0) {
            auto connection_header{m_headers.FindFirst("Connection")};
            if (connection_header && ToLower(connection_header.value()) == "keep-alive") {
                res.headers.Write("Connection", "keep-alive");
                keep_alive = true;
                // HTTP/1.0 connections are closed by default so EOF is sufficient
                // to indicate end of the body. Adding Content-Length a special case.
                if (needs_body) needs_content_length = true;
            }
        }

        // HTTP/1.1
        if (m_version.minor >= 1) {
            const int64_t now_seconds{TicksSinceEpoch<std::chrono::seconds>(NodeClock::now())};
            res.headers.Write("Date", FormatRFC1123DateTime(now_seconds));

            // HTTP/1.1 connections are kept alive by default and always require Content-Length.
            if (needs_body) needs_content_length = true;

            // Default for HTTP/1.1
            keep_alive = true;
        }
    }

    if (needs_content_length) {
        res.headers.Write("Content-Length", util::ToString(reply_body.size()));
    }

    if (needs_body && !res.headers.FindFirst("Content-Type")) {
        // Default type from libevent evhttp_new_object()
        res.headers.Write("Content-Type", "text/html; charset=ISO-8859-1");
    }

    auto connection_header{m_headers.FindFirst("Connection")};
    if (connection_header && ToLower(connection_header.value()) == "close") {
        // Might not exist already but we need to replace it, not append to it
        res.headers.RemoveAll("Connection");

        res.headers.Write("Connection", "close");
        keep_alive = false;
    }

    std::shared_ptr client{m_client.lock()};
    if (keep_alive && client && client->ConnectionsWaiting()) {
        // The server is at -rpcmaxconnections and other connections are
        // waiting for a free slot: close this connection after the reply, so
        // that one of them can be accepted. Telling the client in the reply
        // avoids the race of evicting an idle connection that the client is
        // about to reuse.
        res.headers.RemoveAll("Connection");
        res.headers.Write("Connection", "close");
        keep_alive = false;
        LogDebug(BCLog::HTTP,
                 "Closing connection to HTTP client %s (id=%llu) after the reply, as connections are waiting",
                 client->GetOrigin(),
                 client->GetId());
    }

    if (client) {
        client->Send(res, reply_body, keep_alive);
    }
}

void HTTPRemoteClient::Send(const HTTPResponse& res, std::span<const std::byte> reply_body, bool keep_alive)
{
    m_keep_alive = keep_alive;

    // Serialize the response headers
    const std::string headers{res.StringifyHeaders()};
    const auto headers_bytes{std::as_bytes(std::span{headers})};

    bool send_buffer_was_empty{false};
    // Fill the send buffer with the complete serialized response headers + body
    {
        LOCK(m_send_mutex);
        send_buffer_was_empty = m_send_buffer.empty();
        m_send_buffer.insert(m_send_buffer.end(), headers_bytes.begin(), headers_bytes.end());

        // We've been using std::span up until now but it is finally time to copy
        // data. The original data will go out of scope when WriteReply() returns.
        // This is analogous to the memcpy() in libevent's evbuffer_add()
        m_send_buffer.insert(m_send_buffer.end(), reply_body.begin(), reply_body.end());

        // If the buffer already held data, the I/O thread is (or soon will be)
        // draining it, so flag that there is more data to send. This must happen
        // while holding m_send_mutex and while the buffer is known non-empty:
        // setting m_send_ready after releasing the lock would race with the I/O
        // thread draining the buffer to empty and clearing m_send_ready in
        // between, leaving m_send_ready set on an empty buffer. The I/O loop would
        // then only ever poll the socket for writeability, never read the client's
        // next request, and wedge the connection.
        if (!send_buffer_was_empty) m_send_ready = true;
    }

    LogDebug(
        BCLog::HTTP,
        "HTTPResponse (status code: %d size: %lld) added to send buffer for client %s (id=%llu)",
        res.status,
        headers_bytes.size() + reply_body.size(),
        m_origin,
        m_id);

    // If the send buffer was empty before we wrote this reply, we can try an
    // optimistic send akin to CConnman::PushMessage() in which we
    // push the data directly out the socket to client right now, instead
    // of waiting for the next iteration of the I/O loop.
    if (send_buffer_was_empty) {
        MaybeSendBytesFromBuffer();
    }

    // Signal to the I/O loop that we are ready to handle the next request.
    m_req_busy = false;
}

CService HTTPRequest::GetPeer() const
{
    if (std::shared_ptr c{m_client.lock()}) {
        return c->GetPeer();
    } else {
        return {};
    }
}

std::optional<std::string> HTTPRequest::GetQueryParameter(const std::string_view key) const
{
    return GetQueryParameterFromUri(m_target, key);
}

// See libevent http.c evhttp_parse_query_impl()
// and https://www.rfc-editor.org/rfc/rfc3986#section-3.4
std::optional<std::string> GetQueryParameterFromUri(const std::string_view uri, const std::string_view key)
{
    // find query in URI
    size_t start = uri.find('?');
    if (start == std::string::npos) return std::nullopt;
    size_t end = uri.find('#', start);
    if (end == std::string::npos) {
        end = uri.length();
    }
    const std::string_view query{uri.data() + start + 1, end - start - 1};
    // find requested parameter in query
    const std::vector<std::string_view> params{Split<std::string_view>(query, "&")};
    for (const std::string_view& param : params) {
        size_t delim = param.find('=');
        if (key == UrlDecode(param.substr(0, delim))) {
            if (delim == std::string::npos) {
                return "";
            } else {
                return std::string(UrlDecode(param.substr(delim + 1)));
            }
        }
    }
    return std::nullopt;
}

std::optional<std::string> HTTPRequest::GetHeader(const std::string_view hdr) const
{
    return m_headers.FindFirst(hdr);
}

void HTTPRequest::WriteHeader(std::string&& hdr, std::string&& value)
{
    m_response_headers.Write(std::move(hdr), std::move(value));
}

util::Expected<void, std::string> HTTPServer::BindAndStartListening(const CService& to)
{
    // Create socket for listening for incoming connections
    sockaddr_storage storage;
    auto sa = reinterpret_cast<sockaddr*>(&storage);
    socklen_t len{sizeof(storage)};
    if (!to.GetSockAddr(sa, &len)) {
        return util::Unexpected{strprintf("Bind address family for %s not supported", to.ToStringAddrPort())};
    }

    std::unique_ptr<Sock> sock{CreateSock(to.GetSAFamily(), SOCK_STREAM, IPPROTO_TCP)};
    if (!sock) {
        return util::Unexpected{strprintf("Cannot create %s listen socket: %s",
                                          to.ToStringAddrPort(),
                                          NetworkErrorString(WSAGetLastError()))};
    }

#ifdef WIN32
    // Prevent another application from binding to the same address and port and
    // intercepting RPC credentials.
    // SO_REUSEADDR on Windows is non-exclusive so another process could bind to
    // the same port.
    if (sock->SetSockOpt(SOL_SOCKET, SO_EXCLUSIVEADDRUSE, &SOCKET_OPTION_TRUE, sizeof(SOCKET_OPTION_TRUE)) == SOCKET_ERROR) {
        return util::Unexpected{strprintf("Cannot set SO_EXCLUSIVEADDRUSE on %s listen socket: %s",
                                          to.ToStringAddrPort(),
                                          NetworkErrorString(WSAGetLastError()))};
    }
#else
    // Allow binding if the port is still in TIME_WAIT state after
    // the program was closed and restarted.
    if (sock->SetSockOpt(SOL_SOCKET, SO_REUSEADDR, &SOCKET_OPTION_TRUE, sizeof(SOCKET_OPTION_TRUE)) == SOCKET_ERROR) {
        LogDebug(BCLog::HTTP,
                 "Cannot set SO_REUSEADDR on %s listen socket: %s, continuing anyway",
                 to.ToStringAddrPort(),
                 NetworkErrorString(WSAGetLastError()));
    }
#endif

    // some systems don't have IPV6_V6ONLY but are always v6only; others do have the option
    // and enable it by default or not. Try to enable it, if possible.
    if (to.IsIPv6()) {
#ifdef IPV6_V6ONLY
        if (sock->SetSockOpt(IPPROTO_IPV6, IPV6_V6ONLY, &SOCKET_OPTION_TRUE, sizeof(SOCKET_OPTION_TRUE)) == SOCKET_ERROR) {
            LogDebug(BCLog::HTTP,
                     "Cannot set IPV6_V6ONLY on %s listen socket: %s, continuing anyway",
                     to.ToStringAddrPort(),
                     NetworkErrorString(WSAGetLastError()));
        }
#endif
#ifdef WIN32
        int prot_level{PROTECTION_LEVEL_UNRESTRICTED};
        if (sock->SetSockOpt(IPPROTO_IPV6,
                             IPV6_PROTECTION_LEVEL,
                             &prot_level,
                             sizeof(prot_level)) == SOCKET_ERROR) {
            LogDebug(BCLog::HTTP,
                     "Cannot set IPV6_PROTECTION_LEVEL on %s listen socket: %s, continuing anyway",
                     to.ToStringAddrPort(),
                     NetworkErrorString(WSAGetLastError()));
        }
#endif
    }

    if (sock->Bind(sa, len) == SOCKET_ERROR) {
        const int err{WSAGetLastError()};
        if (err == WSAEADDRINUSE) {
            return util::Unexpected{strprintf("Unable to bind to %s on this computer. %s is probably already running.",
                                              to.ToStringAddrPort(),
                                              CLIENT_NAME)};
        } else {
            return util::Unexpected{strprintf("Unable to bind to %s on this computer (bind returned error %s)",
                                              to.ToStringAddrPort(),
                                              NetworkErrorString(err))};
        }
    }

    // Listen for incoming connections
    if (sock->Listen(SOMAXCONN) == SOCKET_ERROR) {
        return util::Unexpected{strprintf("Cannot listen on %s: %s",
                                          to.ToStringAddrPort(),
                                          NetworkErrorString(WSAGetLastError()))};
    }

    m_listen.emplace_back(std::move(sock));

    return {};
}

void HTTPServer::StopListening()
{
    m_listen.clear();
}

void HTTPServer::StartSocketsThreads()
{
    // The socket handler reads m_allow_subnets in ClientAllowed(). InitHTTPAllowList()
    // must have populated it first; localhost entries are always added, so an empty
    // list means it was never called and every connection is rejected.
    Assume(!m_allow_subnets.empty());

    m_thread_socket_handler = std::thread(&util::TraceThread,
                                          "http",
                                          [this] { ThreadSocketHandler(); });
}

void HTTPServer::JoinSocketsThreads()
{
    if (m_thread_socket_handler.joinable()) {
        m_thread_socket_handler.join();
    }
}

std::unique_ptr<Sock> HTTPServer::AcceptConnection(const Sock& listen_sock, CService& addr)
{
    // Make sure we only operate on our own listening sockets
    Assume(std::ranges::any_of(m_listen, [&](const auto& sock) { return sock.get() == &listen_sock; }));

    sockaddr_storage storage;
    socklen_t len{sizeof(storage)};
    auto sa = reinterpret_cast<sockaddr*>(&storage);

    auto sock{listen_sock.Accept(sa, &len)};

    if (!sock) {
        const int err{WSAGetLastError()};
        if (err != WSAEWOULDBLOCK) {
            LogDebug(BCLog::HTTP,
                     "Cannot accept new connection: %s",
                     NetworkErrorString(err));
        }
        return {};
    }

    // The OS handed us a valid socket but we can't determine its source address.
    if (!addr.SetSockAddr(sa, len)) {
        LogDebug(BCLog::HTTP,
                 "Unknown socket family");
    }

    // Early address-based allow check
    if (!ClientAllowed(addr)) {
        LogDebug(BCLog::HTTP, "Connection from %s rejected: Client network is not allowed HTTP access\n",
                 addr.ToStringAddrPort());
        // Socket destroyed, connection aborted
        return {};
    }

    return sock;
}

HTTPServer::Id HTTPServer::GetNewId()
{
    return m_next_id.fetch_add(1, std::memory_order_relaxed);
}

void HTTPServer::NewSockAccepted(std::unique_ptr<Sock>&& sock, const CService& addr)
{
    if (!sock->IsSelectable()) {
        LogDebug(BCLog::HTTP,
                 "connection from %s dropped: non-selectable socket",
                 addr.ToStringAddrPort());
        return;
    }

    // According to the internet TCP_NODELAY is not carried into accepted sockets
    // on all platforms.  Set it again here just to be sure.
    if (sock->SetSockOpt(IPPROTO_TCP, TCP_NODELAY, &SOCKET_OPTION_TRUE, sizeof(SOCKET_OPTION_TRUE)) == SOCKET_ERROR) {
        LogDebug(BCLog::HTTP, "connection from %s: unable to set TCP_NODELAY, continuing anyway",
                 addr.ToStringAddrPort());
    }

    const Id id{GetNewId()};

    m_connected.push_back(std::make_shared<HTTPRemoteClient>(id, addr, std::move(sock), &m_connections_waiting));
    // Report back to the main thread
    m_connected_size.fetch_add(1, std::memory_order_relaxed);

    LogDebug(BCLog::HTTP,
             "HTTP Connection accepted from %s (id=%llu)",
             addr.ToStringAddrPort(), id);
}

void HTTPServer::SocketHandlerConnected(const IOReadiness& io_readiness) const
{
    for (const auto& [sock, events] : io_readiness.events_per_sock) {
        if (m_interrupt_net) {
            return;
        }

        auto it{io_readiness.httpclients_per_sock.find(sock)};
        if (it == io_readiness.httpclients_per_sock.end()) {
            continue;
        }
        const std::shared_ptr<HTTPRemoteClient>& client{it->second};

        bool send_ready = events.occurred & Sock::SendEvent;
        bool recv_ready = events.occurred & Sock::RecvEvent;
        bool err_ready = events.occurred & Sock::ErrorEvent;

        if (send_ready) {
            // Try to send as much data as is ready for this client.
            // If there's an error we can skip the receive phase for this client
            // because we need to disconnect.
            if (!client->MaybeSendBytesFromBuffer()) {
                recv_ready = false;
            }
            // A client with queued data is polled for writeability instead of
            // readability, so a request it has half-delivered cannot make
            // progress while the response goes out. Restart its completion
            // deadline, because the client is waiting on the server.
            // Nothing is restarted while the socket stays unwriteable, so a
            // client that never reads still times out.
            client->RestartRequestDeadline();
        }

        if (recv_ready || err_ready) {
            client->Receive();
        }
        // Process as much received data as we can.
        // This executes for every client whether or not reading or writing
        // took place because it also (might) parse a request we have already
        // received and pass it to a worker thread.
        if (std::unique_ptr<HTTPRequest> request{HTTPRemoteClient::TryReadRequest(client)})
        {
            LOCK(m_request_dispatcher_mutex);
            m_request_dispatcher(std::move(request));
        }
    }
}

void HTTPRemoteClient::Receive()
{
    char buf[0x10000]; // typical socket buffer is 8K-64K

    const ssize_t nrecv{WITH_LOCK(
        m_sock_mutex,
        return m_sock->Recv(buf, sizeof(buf), MSG_DONTWAIT);)};

    if (nrecv < 0) {
        const int err = WSAGetLastError();
        if (IOErrorIsPermanent(err)) {
            LogDebug(
                BCLog::HTTP,
                "Permanent read error from %s (id=%llu): %s",
                m_origin,
                m_id,
                NetworkErrorString(err));
            m_disconnect = true;
        }
    } else if (nrecv == 0) {
        LogDebug(
            BCLog::HTTP,
            "Received EOF from %s (id=%llu)",
            m_origin,
            m_id);
        m_disconnect = true;
    } else {
        // Reset idle timeout
        m_idle_since = MockableSteadyClock::now();

        // Prevent disconnect until all requests are completely handled.
        m_connection_busy = true;

        // Copy data from socket buffer to client receive buffer
        m_recv_buffer.insert(
            m_recv_buffer.end(),
            buf,
            buf + nrecv);

        m_total_bytes_received += static_cast<uint64_t>(nrecv);
        LogDebug(
            BCLog::HTTP,
            "Received %d bytes from %s (id=%llu): total=%llu buffered=%zu",
            nrecv,
            m_origin,
            m_id,
            m_total_bytes_received,
            m_recv_buffer.size());
    }
}

void HTTPServer::SocketHandlerListening(const Sock::EventsPerSock& events_per_sock)
{
    if (m_stop_accepting) return;
    bool making_room{false};
    for (const auto& sock : m_listen) {
        if (m_interrupt_net) {
            return;
        }
        const auto it = events_per_sock.find(sock);
        if (it != events_per_sock.end() && it->second.occurred & Sock::RecvEvent) {
            if (GetConnectionsCount() < static_cast<size_t>(m_rpcmaxconnections)) {
                // Drain all pending connections from this socket up to the limit.
                // Stop early if the kernel queue is empty (AcceptConnection returns null)
                // or if accepting the last connection brought us to the limit.
                while (GetConnectionsCount() < static_cast<size_t>(m_rpcmaxconnections)) {
                    CService addr_accepted;
                    auto sock_accepted{AcceptConnection(*sock, addr_accepted)};
                    if (!sock_accepted) break;
                    NewSockAccepted(std::move(sock_accepted), addr_accepted);
                }
            } else if (!making_room) {
                // A connection is waiting, but we are at the limit. Make room
                // by evicting the client that has been idle the longest, if
                // any. Its slot is freed by DisconnectClients() at the end of
                // this I/O loop iteration, and the waiting connection is
                // accepted in the next one. Evict at most one client per
                // iteration, since we don't know how many connections are
                // waiting.
                making_room = MakeRoomForConnection();
            }
        }
    }
}

std::shared_ptr<HTTPRemoteClient> HTTPServer::FindClientToEvict(MockableSteadyClock::time_point now) const
{
    std::shared_ptr<HTTPRemoteClient> oldest;
    for (const auto& client : m_connected) {
        if (!client->IsEvictable(now, HTTP_MIN_IDLE_FOR_EVICTION)) continue;
        if (!oldest || client->GetIdleSince() < oldest->GetIdleSince()) {
            oldest = client;
        }
    }
    return oldest;
}

bool HTTPServer::MakeRoomForConnection()
{
    // A client that is already flagged frees its slot in this I/O loop
    // iteration, so there is no need to evict another one.
    if (std::ranges::any_of(m_connected, [](const auto& client) { return client->IsFlaggedForDisconnect(); })) {
        return true;
    }

    const auto now{MockableSteadyClock::now()};
    const std::shared_ptr<HTTPRemoteClient> client{FindClientToEvict(now)};
    if (!client) return false;

    LogDebug(BCLog::HTTP,
             "HTTP connection limit (%d) reached with a new connection waiting, "
             "evicting idle client %s (id=%llu, idle for %dms)",
             m_rpcmaxconnections,
             client->GetOrigin(),
             client->GetId(),
             Ticks<std::chrono::milliseconds>(now - client->GetIdleSince()));
    client->FlagForDisconnect();
    return true;
}

HTTPServer::IOReadiness HTTPServer::GenerateWaitSockets() const
{
    IOReadiness io_readiness;

    // Check the listening sockets for new inbound connections if there is
    // room for them. If the server is already handling its max connected
    // clients count, only check them if an idle client could be evicted to
    // make room (see SocketHandlerListening()). Otherwise, leave new
    // connections in the kernel's queue until space in the application opens
    // up (or the client times out on its own): polling a listening socket with
    // a connection we can't accept would turn the I/O loop into a busy loop.
    if (GetConnectionsCount() < static_cast<size_t>(m_rpcmaxconnections) ||
        (!m_stop_accepting && FindClientToEvict(MockableSteadyClock::now()))) {
        for (const auto& sock : m_listen) {
            io_readiness.events_per_sock.emplace(sock, Sock::Events{Sock::RecvEvent});
        }
    }

    for (const auto& http_client : m_connected) {
        // Safely copy the shared pointer to the socket
        std::shared_ptr<Sock> sock{http_client->GetSock()};

        // Event choice:
        //   1. ReadyToSend() (m_send_ready set) -> Send
        //      m_send_ready stays set while the send buffer still has data to
        //      drain, so we keep sending and do not Recv. This is also how the
        //      send-throttle applies backpressure: while the send buffer is
        //      full, TryReadRequest() holds a completed request back from a
        //      worker, so nothing new is read until send has drained.
        //   2. Else, m_req is incomplete and needs more data, or there is no
        //      m_req at all and the recv buffer is empty -> Recv
        //   3. Else (no parse in progress, leftover bytes in m_recv_buffer) -> 0
        //      Stay in the I/O map so TryReadRequest() drains the buffer first.
        //      Extra pipelined data waits in the kernel socket buffer
        //      (TCP backpressure), not in m_recv_buffer.
        //
        // Lock-order safety: the convention established by
        // MaybeSendBytesFromBuffer() is to take m_send_mutex before m_sock_mutex.
        // In this loop GetSock() (above) takes m_sock_mutex and ReadyToSend()
        // (below) takes m_send_mutex; both are scoped, so each lock is released
        // before the next is taken and they stay separate critical sections.
        // Holding m_sock_mutex while acquiring m_send_mutex would invert that
        // order and risk a lock-order-inversion deadlock.
        Sock::Event event{0};
        if (http_client->ReadyToSend()) {
            event = Sock::SendEvent;
        } else if (http_client->GetRequest() != nullptr || http_client->ReceiveBufferEmpty()) {
            // Mid-parse (need more bytes) or buffer empty.
            event = Sock::RecvEvent;
        }

        io_readiness.events_per_sock.emplace(sock, Sock::Events{event});
        io_readiness.httpclients_per_sock.emplace(sock, http_client);
    }

    return io_readiness;
}

/// \anchor http
void HTTPServer::ThreadSocketHandler()
{
    while (!m_interrupt_net) {
        // Check for the readiness of the already connected sockets and the
        // listening sockets in one call ("readiness" as in poll(2) or
        // select(2)). If none are ready, wait for a short while and return
        // empty sets.
        auto io_readiness{GenerateWaitSockets()};
        if (io_readiness.events_per_sock.empty() ||
            // WaitMany() may as well be a static method, the context of the first Sock in the vector is not relevant.
            !io_readiness.events_per_sock.begin()->first->WaitMany(SELECT_TIMEOUT,
                                                                   io_readiness.events_per_sock)) {
            m_interrupt_net.sleep_for(SELECT_TIMEOUT);
        }

        // Service (send/receive) each of the already connected sockets.
        SocketHandlerConnected(io_readiness);

        // Accept new connections from listening sockets.
        SocketHandlerListening(io_readiness.events_per_sock);

        // Disconnect any clients that have been flagged.
        DisconnectClients();

        // Let replies close their connections while others are waiting.
        UpdateConnectionsWaiting();
    }
}

void HTTPServer::UpdateConnectionsWaiting()
{
    bool waiting{false};
    if (!m_stop_accepting && GetConnectionsCount() >= static_cast<size_t>(m_rpcmaxconnections)) {
        for (const auto& sock : m_listen) {
            Sock::Event occurred{0};
            if (sock->Wait(/*timeout=*/0ms, Sock::RecvEvent, &occurred) && (occurred & Sock::RecvEvent)) {
                waiting = true;
                break;
            }
        }
    }
    m_connections_waiting = waiting;
}

std::unique_ptr<HTTPRequest> HTTPRemoteClient::TryReadRequest(const std::shared_ptr<HTTPRemoteClient>& client)
{
    // If we are already handling a request from
    // this client, do nothing. We'll check again on the next I/O
    // loop iteration.
    if (client->m_req_busy) return nullptr;

    if (!client->m_req) {
        client->m_req = std::make_unique<HTTPRequest>(client);
    }

    return client->TryReadRequestInternal();
}

std::unique_ptr<HTTPRequest> HTTPRemoteClient::TryReadRequestInternal()
{
    try {
        if (!m_recv_buffer.empty()) {
            // Start the completion deadline when the first bytes of a request arrive.
            // Later reads must not restart it, otherwise a client could hold on to the
            // connection forever by sending one byte every -rpcservertimeout seconds.
            // A complete request held back below while the send buffer is full
            // doesn't start one. Bytes left in the receive buffer belong to the
            // next request and wait until this one reaches a worker.
            if (!m_request_since && m_req->GetState() != HTTPRequest::State::Complete) {
                m_request_since = MockableSteadyClock::now();
            }

            // Read data from the buffer into the current request
            LineReader reader(m_recv_buffer, MAX_HEADERS_SIZE);
            try {
                if (m_req->Load(reader) == HTTPRequest::State::Complete) {
                    // The request is complete, so its deadline no longer applies.
                    // Anything left in the buffer belongs to the next request and
                    // starts a new deadline.
                    m_request_since.reset();
                }
            } catch (...) {
                m_recv_buffer.clear();
                throw;
            }

            // Remove the bytes read out of the buffer.
            m_recv_buffer.erase(
                m_recv_buffer.begin(),
                m_recv_buffer.begin() + reader.Consumed());
        }
    } catch (const ContentTooLargeError& e) {
        LogDebug(
            BCLog::HTTP,
            "HTTP request body too large from client %s (id=%llu): %s",
            m_origin,
            m_id,
            e.what());

        WriteNoStoreErrorReply(*m_req, HTTP_CONTENT_TOO_LARGE);
        m_disconnect = true;
        return nullptr;
    } catch (const std::runtime_error& e) {
        LogDebug(
            BCLog::HTTP,
            "Error reading HTTP request from client %s (id=%llu): %s",
            m_origin,
            m_id,
            e.what());

        // We failed to read a complete request from the buffer
        WriteNoStoreErrorReply(*m_req, HTTP_BAD_REQUEST);
        m_disconnect = true;
        return nullptr;
    }

    // If the request is ready, hand it to a worker.
    if (m_req->GetState() == HTTPRequest::State::Complete) {
        // Unless this client's send buffer is full: in that case hold the
        // parsed request here instead of moving it to a worker. This prevents
        // the server from reading any more data from this client until they
        // drain their end of the socket, and prevents the server from packing
        // more responses into the send buffer.
        const size_t buffer_used{WITH_LOCK(
            m_send_mutex,
            return m_send_buffer.size();)};
        if (buffer_used > MAX_BODY_SIZE) return nullptr;
        LogDebug(
            BCLog::HTTP,
            "Received a %s request for %s from %s (id=%llu)",
            RequestMethodString(m_req->GetRequestMethod()),
            m_req->GetURI(),
            m_origin,
            m_id);

        m_req_busy = true;
        return std::move(m_req);
    }

    return nullptr;
}

void HTTPServer::DisconnectClients()
{
    const auto now{MockableSteadyClock::now()};
    size_t erased = std::erase_if(m_connected, [&](auto& client) {
        bool disconnect{client->ShouldDisconnect(now,
                                                 m_rpcservertimeout,
                                                 /*disconnect_all=*/m_disconnect_all_clients)};
        if (disconnect) {
            LogDebug(BCLog::HTTP,
                "Disconnecting HTTP client %s (id=%llu)",
                client->GetOrigin(),
                client->GetId());
        }
        return disconnect;
    });
    if (erased > 0) {
        // Report back to the main thread
        m_connected_size.fetch_sub(erased, std::memory_order_relaxed);
    }
}

bool HTTPRemoteClient::ShouldDisconnect(MockableSteadyClock::time_point now, std::chrono::seconds rpcservertimeout, bool disconnect_all) const
{
    // Disconnect this client due to error or end of communication
    // May drop unsent data if we are closing due to error.
    if (m_disconnect) {
        // We should already have logged the reason when we set m_disconnect.
        return true;
    // Check for idle timeout. We reset the timer when we send and receive data,
    // but if the server is busy handling a request we should ignore the timeout until
    // the reply is sent. If we did erase the shared_ptr<HTTPRemoteClient> reference in m_connected
    // while the server is busy with a request, it might be prematurely dropped before
    // the response has been sent, or if the HTTPRequest was holding a temporary shared_ptr
    // client on a worker thread - it would keep the socket open even after "disconnecting".
    } else if (rpcservertimeout.count() > 0 &&
               now - m_idle_since.load() > rpcservertimeout &&
               !m_req_busy) {
        LogDebug(BCLog::HTTP,
                 "HTTP client idle timeout %s (id=%llu)",
                 m_origin,
                 m_id);
        return true;
    // Then check the request completion deadline. A client that keeps sending
    // data without ever finishing a request resets the idle timer with every
    // read, so that timer alone would let it hold a connection slot forever.
    // The deadline starts when the first byte of a request arrives and is not
    // extended by later reads, see m_request_since. Parsing clears it before
    // the request goes to a worker thread, so it is never armed while one is
    // busy, and disconnecting a client a worker still owes a response would
    // be unsafe.
    } else if (rpcservertimeout.count() > 0 &&
               m_request_since &&
               now - *m_request_since > rpcservertimeout &&
               Assume(!m_req_busy)) {
        LogDebug(BCLog::HTTP,
                 "HTTP client took too long to send a complete request %s (id=%llu)",
                 m_origin,
                 m_id);
        return true;
    // Disconnect this client because the server is shutting down and we need to
    // disconnect all clients... Unless the client is still being handled by a
    // worker thread, in which case we'd rather continue the I/O loop (but might
    // not complete sending back the full response).
    } else if (disconnect_all && !m_connection_busy) {
        return true;
    } else {
        // No reason to disconnect.
        return false;
    }
}

bool HTTPRemoteClient::IsEvictable(MockableSteadyClock::time_point now, std::chrono::milliseconds min_idle) const
{
    // m_connection_busy is set when any data is received and only cleared once
    // a response has been completely sent, so a client that is not busy has
    // had all its requests answered and has not started a new one since.
    // m_req_busy and m_recv_buffer are checked as well, to be safe.
    return !m_disconnect &&
           !m_req_busy &&
           !m_connection_busy &&
           m_recv_buffer.empty() &&
           now - m_idle_since.load() >= min_idle;
}

void HTTPServer::ClearConnectedClients()
{
    Assume(!m_thread_socket_handler.joinable()); // must be called after JoinSocketsThreads()
    if (m_connected.empty()) return;
    LogWarning("Force-disconnecting %d HTTP client(s) that did not disconnect gracefully", m_connected.size());
    m_connected_size.fetch_sub(m_connected.size(), std::memory_order_relaxed);
    m_connected.clear();
}

HTTPRequest::State HTTPRequest::Load(util::LineReader& reader)
{
    try {
        switch (m_state) {
        case HTTPRequest::State::Init:
            if (!LoadControlData(reader)) break;
            m_state = HTTPRequest::State::NeedsHeaders;
            [[fallthrough]];

        case HTTPRequest::State::NeedsHeaders:
            if (!LoadHeaders(reader)) break;
            m_state = HTTPRequest::State::NeedsBody;
            [[fallthrough]];

        case HTTPRequest::State::NeedsBody:
            if (!LoadBody(reader)) break;
            m_state = HTTPRequest::State::Complete;
            [[fallthrough]];

        case HTTPRequest::State::Complete:
        case HTTPRequest::State::Error:
            break;
        } // no default case, so the compiler can warn about missing cases
    } catch (...) {
        // Don't try to read any more data for this request
        m_state = HTTPRequest::State::Error;
        throw;
    }
    return m_state;
}

bool HTTPRemoteClient::MaybeSendBytesFromBuffer()
{
    // Send as much data from this client's buffer as we can
    LOCK(m_send_mutex);
    if (!m_send_buffer.empty()) {
        // Socket flags (See kernel docs for send(2) and tcp(7) for more details).
        // MSG_NOSIGNAL: If the remote end of the connection is closed,
        //               fail with EPIPE (an error) as opposed to triggering
        //               SIGPIPE which terminates the process.
        // MSG_DONTWAIT: Makes the send operation non-blocking regardless of socket blocking mode.
        // MSG_MORE:     We do not set this flag here because http responses are usually
        //               small and we want the kernel to send them right away. Setting MSG_MORE
        //               would "cork" the socket to prevent sending out partial frames.
        int flags{MSG_NOSIGNAL | MSG_DONTWAIT};

        // Try to send bytes through socket
        ssize_t bytes_sent;
        {
            LOCK(m_sock_mutex);
            bytes_sent = m_sock->Send(m_send_buffer.data(),
                                      m_send_buffer.size(),
                                      flags);
        }

        if (bytes_sent < 0) {
            // Something went wrong
            const int err{WSAGetLastError()};
            if (!IOErrorIsPermanent(err)) {
                // The error can be safely ignored, try the send again on the next I/O loop.
                m_send_ready = true;
                m_connection_busy = true;
                return true;
            } else {
                // Unrecoverable error, log and disconnect client.
                LogDebug(
                    BCLog::HTTP,
                    "Error sending HTTP response data to client %s (id=%llu): %s",
                    m_origin,
                    m_id,
                    NetworkErrorString(err));
                m_send_ready = false;
                m_disconnect = true;

                // Do not attempt to read from this client.
                return false;
            }
        }

        // Successful send, remove sent bytes from our local buffer.
        Assume(static_cast<size_t>(bytes_sent) <= m_send_buffer.size());
        m_send_buffer.erase(m_send_buffer.begin(),
                            m_send_buffer.begin() + bytes_sent);

        LogDebug(
            BCLog::HTTP,
            "Sent %d bytes to client %s (id=%llu)",
            bytes_sent,
            m_origin,
            m_id);

        // This check is inside the if(!empty) block meaning "there was data but now its gone".
        // We wouldn't want to change the flags if MaybeSendBytesFromBuffer() was called
        // on an already-empty m_send_buffer because the connection might have just been opened.
        if (m_send_buffer.empty()) {
            m_send_ready = false;
            m_connection_busy = false;

            // Our work is done here
            if (!m_keep_alive) {
                LogDebug(
                    BCLog::HTTP,
                    "Done sending to client without keep-alive %s (id=%llu)",
                    m_origin,
                    m_id);
                m_disconnect = true;
                // Do not attempt to read from this client.
                return false;
            }
        } else {
            // The send buffer isn't flushed yet, try to push more on the next loop.
            m_send_ready = true;
            m_connection_busy = true;
        }

        // Finally, reset idle timeout
        m_idle_since = MockableSteadyClock::now();
    }

    return true;
}

bool InitHTTPServer()
{
    // Create HTTPServer
    g_http_server = std::make_unique<HTTPServer>(MaybeDispatchRequestToWorker);

    if (!g_http_server->InitHTTPAllowList()) {
        return false;
    }

    g_http_server->SetServerTimeout(std::chrono::seconds(gArgs.GetIntArg("-rpcservertimeout", DEFAULT_HTTP_SERVER_TIMEOUT)));
    g_http_server->SetMaxConnections(std::max(gArgs.GetArg<int>("-rpcmaxconnections", DEFAULT_MAX_HTTP_CONNECTIONS), 1));

    // Bind HTTP server to specified addresses
    std::vector<std::pair<std::string, uint16_t>> endpoints{GetBindAddresses()};
    bool bind_success{false};
    for (const auto& [address_string, port] : endpoints) {
        LogInfo("Binding RPC on address %s port %i", address_string, port);
        const std::optional<CService> addr{Lookup(address_string, port, false)};
        if (addr) {
            if (addr->IsBindAny()) {
                LogWarning("The RPC server is not safe to expose to untrusted networks such as the public internet");
            }
            auto result{g_http_server->BindAndStartListening(addr.value())};
            if (!result) {
                LogWarning("Binding RPC on address %s failed: %s", addr->ToStringAddrPort(), result.error());
            } else {
                bind_success = true;
            }
        } else {
            LogWarning("Could not bind RPC on address %s port %i: Address lookup failed.", address_string, port);
        }
    }

    if (!bind_success) {
        LogError("Unable to bind any endpoint for RPC server");
        return false;
    }

    LogDebug(BCLog::HTTP, "Initialized HTTP server");

    g_max_queue_depth = std::max(gArgs.GetArg<int>("-rpcworkqueue", DEFAULT_HTTP_WORKQUEUE), 1);
    LogDebug(BCLog::HTTP, "set work queue of depth %d\n", g_max_queue_depth);

    return true;
}

void StartHTTPServer()
{
    auto rpcThreads{std::max(gArgs.GetArg<int>("-rpcthreads", DEFAULT_HTTP_THREADS), 1)};
    LogInfo("Starting HTTP server with %d worker threads", rpcThreads);
    g_threadpool_http.Start(rpcThreads);
    g_http_server->StartSocketsThreads();
}

void InterruptHTTPServer()
{
    LogDebug(BCLog::HTTP, "Interrupting HTTP server");
    if (g_http_server) {
        // Reject all new requests
        g_http_server->SetRequestHandler(RejectRequest);
    }

    // Interrupt pool after disabling requests
    g_threadpool_http.Interrupt();
}

void StopHTTPServer()
{
    LogDebug(BCLog::HTTP, "Stopping HTTP server");

    LogDebug(BCLog::HTTP, "Waiting for HTTP worker threads to exit\n");
    g_threadpool_http.Stop();

    if (g_http_server) {
        // Must precede DisconnectAllClients(): a connection accepted after
        // GetConnectionsCount() returns 0 would survive into the destructor.
        g_http_server->StopAccepting();
        // Disconnect clients as their remaining responses are flushed
        g_http_server->DisconnectAllClients();
        // Wait 30 seconds for all disconnections
        LogDebug(BCLog::HTTP, "Waiting for HTTP clients to disconnect gracefully");
        const auto deadline{NodeClock::now() + 30s};
        while (g_http_server->GetConnectionsCount() != 0) {
            if (NodeClock::now() > deadline) {
                LogWarning("Timeout waiting for HTTP clients to disconnect gracefully, continuing shutdown");
                break;
            }
            std::this_thread::sleep_for(50ms);
        }
        // Break HTTPServer I/O loop: stop accepting connections, sending and receiving data
        g_http_server->InterruptNet();
        // Wait for HTTPServer I/O thread to exit
        g_http_server->JoinSocketsThreads();
        // Force-remove any clients that survived the graceful wait
        g_http_server->ClearConnectedClients();
        // Close all listening sockets
        g_http_server->StopListening();
    }
    LogDebug(BCLog::HTTP, "Stopped HTTP server");
}
