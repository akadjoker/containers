#pragma once

#include "function.hpp"
#include "http.hpp"
#include "socket.hpp"
#include "stream.hpp"
#include "thread.hpp"

namespace ct
{
    class HttpServer
    {
    public:
        using Handler = Function<void(const HttpRequest &, HttpResponse &)>;
        /* Fills the answer to a request the server refuses before any route sees it: status 413 when the body is over the
           parser's limit (why says the limit). The response comes with status and a text body; the handler may change both. */
        using ErrorHandler = Function<void(int status, StringView why, HttpResponse &)>;
        /* A request whose answer may come later, from another thread. true: the response is the answer. false: whoever does the
           work calls respond(ticket, response); until then the connection waits, with no idle timeout, and the others go on. */
        using DeferredHandler = Function<bool(const HttpRequest &, HttpResponse &, std::uint64_t ticket)>;
        /* The client closed before its answer came: the ticket is no longer good. Called in poll(). */
        using AbandonedHandler = Function<void(std::uint64_t ticket)>;
        /* After a 413 the rest of the body is read and dropped, up to this many bytes, so the client gets the answer and not a reset. */
        enum : std::size_t { kMaxDrain = 64u * 1024u * 1024u };

        enum : unsigned { kDefaultMaxConnections = 1024, kDefaultIdleTimeoutMs = 30000 };
        explicit HttpServer(unsigned max_connections = kDefaultMaxConnections) noexcept
            : running_(0), accept_backoff_(0), max_connections_(max_connections ? max_connections : kDefaultMaxConnections),
              idle_timeout_ms_(kDefaultIdleTimeoutMs) {}
        void set_max_connections(unsigned count) noexcept { max_connections_ = count ? count : kDefaultMaxConnections; }
        void set_idle_timeout_ms(unsigned ms) noexcept { idle_timeout_ms_ = ms; }
        unsigned max_connections() const noexcept { return max_connections_; }
        unsigned idle_timeout_ms() const noexcept { return idle_timeout_ms_; }
        std::size_t connection_count() const noexcept { return connections_.size(); }
        ~HttpServer() { stop(); }
        HttpServer(const HttpServer &) = delete;
        HttpServer &operator=(const HttpServer &) = delete;

        void route_deferred(StringView method, StringView pattern, DeferredHandler handler)
        {
            Route route;
            route.method = String(method);
            route.pattern = String(pattern);
            route.deferred = detail::move(handler);
            routes_.push_back(detail::move(route));
        }
        void on_abandoned(AbandonedHandler handler) { abandoned_handler_ = detail::move(handler); }

        /* The answer of a deferred request, from any thread, once; an answer to a ticket that was abandoned is dropped. The
           server object must be alive. */
        void respond(std::uint64_t ticket, HttpResponse response)
        {
            {
                LockGuard guard(answers_mutex_);
                answers_.push_back(Answer{ticket, detail::move(response)});
            }
            wake();
        }

        /* Ends the wait of poll() at once, or the next one. From any thread, after listen(). */
        void wake() noexcept
        {
            LockGuard guard(answers_mutex_);
            const char byte = 0;
            if (wake_sender_.valid()) wake_sender_.send_to(&byte, 1, wake_address_);
        }

        void route(StringView method, StringView pattern, Handler handler)
        {
            Route route;
            route.method = String(method);
            route.pattern = String(pattern);
            route.handler = detail::move(handler);
            routes_.push_back(detail::move(route));
        }

        void on_error(ErrorHandler handler) { error_handler_ = detail::move(handler); }

        void serve_files(StringView url_prefix, StringView directory)
        {
            static_dirs_.push_back(StaticDir{String(url_prefix), String(directory)});
        }

        bool listen(const Address &address, NetError *error = nullptr)
        {
            stop();
            listener_.close();
            connections_.clear();
            if (!listener_.bind(address, error) || !listener_.listen())
            {
                if (error && !*error) *error = listener_.last_error();
                return false;
            }
            if (!listener_.set_nonblocking(true))
            {
                if (error) *error = listener_.last_error();
                listener_.close();
                return false;
            }
            {
                LockGuard guard(answers_mutex_);
                answers_.clear();
                Address loopback;
                Address::parse("127.0.0.1", 0, loopback);
                if (!wake_receiver_.bind(loopback, error) || !wake_receiver_.set_nonblocking(true) || !wake_sender_.bind(loopback, error))
                {
                    listener_.close();
                    return false;
                }
                wake_address_ = wake_receiver_.local_address();
            }
            running_.store(1);
            return true;
        }

        void run()
        {
            while (running_.load()) poll(100);
            connections_.clear();
            listener_.close();
        }

        void stop() noexcept
        {
            running_.store(0);
        }

        void poll(unsigned timeout_ms)
        {
            if (!running_.load() || !listener_.valid()) return;
            Poller poller;
            poller.add(listener_, accept_backoff_ ? 0u : static_cast<unsigned>(Poller::Readable));
            poller.add(wake_receiver_, Poller::Readable);
            for (std::size_t i = 0; i < connections_.size(); ++i)
                poller.add(connections_[i].stream, connections_[i].output.empty() ? Poller::Readable : Poller::Writable);
            if (poller.wait(timeout_ms) < 0) return;
            const std::uint64_t now = Thread::monotonic_ms();
            if (poller.readable(1))
            {
                char ignored[64];
                while (wake_receiver_.recv_from(ignored, sizeof(ignored)) >= 0) {}
            }
            if (accept_backoff_) --accept_backoff_;
            else if (poller.readable(0)) accept_ready(now);
            const std::size_t first = 2;
            for (std::size_t i = connections_.size(); i-- > 0;)
            {
                const std::size_t event = i + first;
                if (event >= poller.size()) continue;
                Connection &connection = connections_[i];
                bool keep = true;
                if (poller.error(event)) keep = false;
                else if (connection.ticket) keep = !poller.readable(event) || hold_ready(connection);
                else if (poller.readable(event) && connection.output.empty()) { connection.last_activity = now; keep = read_ready(connection); }
                else if (poller.writable(event) && !connection.output.empty()) { connection.last_activity = now; keep = write_ready(connection); }
                else if (idle_timeout_ms_ && now - connection.last_activity > idle_timeout_ms_) keep = false;
                if (keep) continue;
                const std::uint64_t abandoned = connection.ticket;
                connections_.erase(connections_.begin() + i);
                if (abandoned && abandoned_handler_) abandoned_handler_(abandoned);
            }
            take_answers(now);
        }

        bool running() const noexcept { return running_.load() != 0; }
        Address local_address() const noexcept { return listener_.local_address(); }

    private:
        struct Route { String method, pattern; Handler handler; DeferredHandler deferred; };
        struct Answer { std::uint64_t ticket; HttpResponse response; };
        enum : std::size_t { kMaxHeld = 64u * 1024u }; /* what a client may send ahead while its answer is awaited */
        struct Connection
        {
            TcpStream stream;
            HttpParser parser;
            String output;
            bool close_after = false;
            bool draining = false; /* answered and closing: what the client still sends is read and dropped */
            std::size_t drained = 0;
            std::uint64_t last_activity = 0;
            std::uint64_t ticket = 0; /* of the request whose answer comes later */
            bool head_request = false;
            String held; /* what arrived after that request */
        };

        static StringView segment(StringView path, std::size_t &at)
        {
            while (at < path.size() && path[at] == '/') ++at;
            std::size_t start = at;
            while (at < path.size() && path[at] != '/') ++at;
            return StringView(path.data() + start, at - start);
        }

        static bool match(StringView pattern, StringView path, Vector<HttpParam> &params)
        {
            params.clear();
            std::size_t pi = 0, xi = 0;
            for (;;)
            {
                StringView p = segment(pattern, pi), x = segment(path, xi);
                if (p.size() && p[0] == '*')
                {
                    std::size_t start = xi - x.size();
                    params.push_back(HttpParam{String(p.size() > 1 ? p.substr(1) : StringView("*")), String(path.substr(start))});
                    return true;
                }
                if (p.empty() || x.empty()) return p.empty() && x.empty() && pi == pattern.size() && xi == path.size();
                if (p[0] == ':') params.push_back(HttpParam{String(p.substr(1)), String(x)});
                else if (p != x) return false;
                if (pi == pattern.size() || xi == path.size()) return pi == pattern.size() && xi == path.size();
            }
        }

        void accept_ready(std::uint64_t now)
        {
            for (;;)
            {
                TcpStream stream;
                if (!listener_.accept(stream))
                {
                    if (!listener_.would_block()) accept_backoff_ = 1;
                    break;
                }
                if (connections_.size() >= max_connections_) continue;
                stream.set_nonblocking(true);
                Connection connection;
                connection.stream = detail::move(stream);
                connection.last_activity = now;
                connections_.push_back(detail::move(connection));
            }
        }

        bool read_ready(Connection &connection)
        {
            char buffer[8192];
            for (std::size_t budget = 1024 * 1024; budget >= sizeof(buffer); budget -= sizeof(buffer))
            {
                long count = connection.stream.recv(buffer, sizeof(buffer));
                if (count == 0) return false;
                if (count < 0) return connection.stream.would_block();
                if (connection.draining)
                {
                    connection.drained += static_cast<std::size_t>(count);
                    if (connection.drained > kMaxDrain) return false;
                    continue;
                }
                HttpRequest request;
                HttpParser::State state = connection.parser.feed(buffer, static_cast<std::size_t>(count), request);
                if (state == HttpParser::Error) refuse(connection);
                else if (state == HttpParser::Done) prepare_response(connection, request);
                if (state != HttpParser::NeedMore) break;
            }
            return true;
        }

        /* Nothing is parsed before the answer is out; what matters is whether the client is still there. */
        static bool hold_ready(Connection &connection)
        {
            char buffer[8192];
            const long count = connection.stream.recv(buffer, sizeof(buffer));
            if (count == 0) return false;
            if (count < 0) return connection.stream.would_block();
            if (connection.held.size() + static_cast<std::size_t>(count) > kMaxHeld) return false;
            connection.held.append(buffer, static_cast<std::size_t>(count));
            return true;
        }

        void take_answers(std::uint64_t now)
        {
            Vector<Answer> answers;
            {
                LockGuard guard(answers_mutex_);
                if (answers_.empty()) return;
                answers.swap(answers_);
            }
            for (std::size_t a = 0; a < answers.size(); ++a)
                for (std::size_t i = 0; i < connections_.size(); ++i)
                {
                    Connection &connection = connections_[i];
                    if (connection.ticket != answers[a].ticket) continue;
                    connection.ticket = 0;
                    connection.last_activity = now;
                    finish_response(connection, answers[a].response);
                    break;
                }
        }

        bool write_ready(Connection &connection)
        {
            long count = connection.stream.send(connection.output.data(), connection.output.size());
            if (count < 0) return connection.stream.would_block();
            if (!count) return false;
            connection.output.erase(0, static_cast<std::size_t>(count));
            if (!connection.output.empty()) return true;
            if (connection.close_after)
            {
                /* the answer is out: say no more will come, and read until the client closes (or the drain limit) */
                if (!connection.draining) return false;
                connection.stream.shutdown_write();
                return true;
            }
            connection.parser.reset();
            HttpRequest next;
            String held;
            held.swap(connection.held);
            HttpParser::State state = connection.parser.feed(held.data(), held.size(), next);
            if (state == HttpParser::Done) prepare_response(connection, next);
            else if (state == HttpParser::Error) refuse(connection);
            return true;
        }

        /* The parser gave up: a body over the limit is a 413 that says the limit (the error handler may word it), after which
           the rest of the request is drained; anything else is a bare 400. */
        void refuse(Connection &connection)
        {
            if (!connection.parser.body_too_large()) { bad_request(connection); return; }
            String why("the request body is over the limit of ");
            why.append(String::number(static_cast<unsigned long long>(connection.parser.max_body()))).append(" bytes");
            HttpResponse response;
            response.status = 413;
            response.text(String("Payload Too Large: ").append(why));
            if (error_handler_) error_handler_(413, why, response);
            if (!wire_safe(response)) { bad_request(connection); return; }
            connection.close_after = true;
            connection.draining = true;
            write_head(connection, response, false);
        }

        static void bad_request(Connection &connection)
        {
            connection.close_after = true;
            connection.output = "HTTP/1.1 400 Bad Request\r\nContent-Type: text/plain; charset=utf-8\r\nContent-Length: 11\r\nConnection: close\r\n\r\nBad Request";
        }

        static bool wire_safe(const HttpResponse &response) noexcept
        {
            for (std::size_t i = 0; i < response.headers.size(); ++i)
                if (!detail::http_valid_token(response.headers[i].name) || !detail::http_valid_header_value(response.headers[i].value)) return false;
            return true;
        }

        void prepare_response(Connection &connection, HttpRequest &request)
        {
            HttpResponse response;
            const bool is_head = detail::http_iequal(request.method, "HEAD");
            connection.head_request = is_head;
            StringView requested_connection = request.header("Connection");
            connection.close_after = request.version == "HTTP/1.0"
                ? !detail::http_has_token(requested_connection, "keep-alive")
                : detail::http_has_token(requested_connection, "close");
            bool found = false;
            for (std::size_t i = 0; i < routes_.size(); ++i)
            {
                Route &route = routes_[i];
                const bool method_ok = route.method == "*" || detail::http_iequal(route.method, request.method) ||
                                       (is_head && detail::http_iequal(route.method, "GET"));
                if (method_ok && match(route.pattern, request.path, request.params))
                {
                    if (route.deferred)
                    {
                        const std::uint64_t ticket = ++last_ticket_;
                        if (!route.deferred(request, response, ticket))
                        {
                            connection.ticket = ticket;
                            return;
                        }
                    }
                    else route.handler(request, response);
                    found = true;
                    break;
                }
            }
            if (!found) found = static_response(request, response);
            if (!found) { response.status = 404; response.text("Not Found"); }
            finish_response(connection, response);
        }

        static void finish_response(Connection &connection, HttpResponse &response)
        {
            if (!wire_safe(response))
            {
                response = HttpResponse();
                response.status = 500;
                response.text("Internal Server Error");
                connection.close_after = true;
            }
            write_head(connection, response, connection.head_request);
        }

        static void write_head(Connection &connection, HttpResponse &response, bool is_head)
        {
            const bool status_without_body = (response.status >= 100 && response.status < 200) || response.status == 204 || response.status == 304;
            if (!status_without_body && response.header("Content-Length").empty()) response.set("Content-Length", String::number(static_cast<unsigned long long>(response.body.size())));
            response.set("Connection", connection.close_after ? StringView("close") : StringView("keep-alive"));
            connection.output.clear();
            connection.output.append("HTTP/1.1 ").append_number(response.status).append(" ").append(reason(response.status)).append("\r\n");
            for (std::size_t i = 0; i < response.headers.size(); ++i)
                connection.output.append(response.headers[i].name).append(": ").append(response.headers[i].value).append("\r\n");
            connection.output.append("\r\n");
            if (!is_head && !status_without_body) connection.output.append(response.body);
        }

        static const char *reason(int status) noexcept
        {
            switch (status)
            {
            case 200: return "OK"; case 201: return "Created"; case 202: return "Accepted"; case 204: return "No Content";
            case 400: return "Bad Request"; case 401: return "Unauthorized"; case 403: return "Forbidden";
            case 404: return "Not Found"; case 405: return "Method Not Allowed"; case 413: return "Payload Too Large";
            case 415: return "Unsupported Media Type"; case 500: return "Internal Server Error"; case 503: return "Service Unavailable";
            default: return "Status";
            }
        }

        bool static_response(const HttpRequest &request, HttpResponse &response)
        {
            if (!detail::http_iequal(request.method, "GET") && !detail::http_iequal(request.method, "HEAD")) return false;
            for (std::size_t i = 0; i < static_dirs_.size(); ++i)
            {
                const StaticDir &entry = static_dirs_[i];
                StringView prefix(entry.prefix), path(request.path);
                if (!path.starts_with(prefix)) continue;
                if (path.size() > prefix.size() && !prefix.empty() && prefix.back() != '/' && path[prefix.size()] != '/') continue;
                StringView relative = path.substr(prefix.size());
                while (!relative.empty() && relative.front() == '/') relative.remove_prefix(1);
                if (relative.empty() || unsafe_path(relative)) return false;
                String filename(entry.directory);
                if (!filename.empty() && filename.back() != '/' && filename.back() != '\\') filename.append("/");
                filename.append(relative.data(), relative.size());
                Vector<std::uint8_t> bytes;
                if (!File::read_all(filename, bytes)) continue;
                response.status = 200;
                response.set("Content-Type", mime(relative));
                response.set("Content-Length", String::number(static_cast<unsigned long long>(bytes.size())));
                if (!detail::http_iequal(request.method, "HEAD") && !bytes.empty())
                    response.body.assign(reinterpret_cast<const char *>(bytes.data()), bytes.size());
                return true;
            }
            return false;
        }

        static bool unsafe_path(StringView path) noexcept
        {
            if (path.find('\\') != StringView::npos) return true;
            std::size_t at = 0;
            while (at <= path.size())
            {
                std::size_t end = at; while (end < path.size() && path[end] != '/') ++end;
                StringView part(path.data() + at, end - at);
                if (part == ".." || part == ".") return true;
                if (end == path.size()) break;
                at = end + 1;
            }
            return false;
        }

        static const char *mime(StringView path) noexcept
        {
            std::size_t dot = path.rfind('.');
            if (dot == StringView::npos) return "application/octet-stream";
            StringView ext = path.substr(dot + 1);
            if (detail::http_iequal(ext, "html") || detail::http_iequal(ext, "htm")) return "text/html; charset=utf-8";
            if (detail::http_iequal(ext, "css")) return "text/css; charset=utf-8";
            if (detail::http_iequal(ext, "js")) return "application/javascript";
            if (detail::http_iequal(ext, "json")) return "application/json";
            if (detail::http_iequal(ext, "png")) return "image/png";
            if (detail::http_iequal(ext, "jpg") || detail::http_iequal(ext, "jpeg")) return "image/jpeg";
            if (detail::http_iequal(ext, "svg")) return "image/svg+xml";
            if (detail::http_iequal(ext, "txt")) return "text/plain; charset=utf-8";
            if (detail::http_iequal(ext, "wasm")) return "application/wasm";
            return "application/octet-stream";
        }

        struct StaticDir { String prefix, directory; };
        TcpListener listener_;
        Vector<Connection> connections_;
        Vector<Route> routes_;
        Vector<StaticDir> static_dirs_;
        ErrorHandler error_handler_;
        AbandonedHandler abandoned_handler_;
        Mutex answers_mutex_; /* over answers_ and the socket that wakes poll() */
        Vector<Answer> answers_;
        UdpSocket wake_receiver_, wake_sender_;
        Address wake_address_;
        std::uint64_t last_ticket_ = 0;
        Atomic<int> running_;
        unsigned accept_backoff_;
        unsigned max_connections_;
        unsigned idle_timeout_ms_;
    };
}
