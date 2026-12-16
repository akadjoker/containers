#pragma once

// Packet peer over UDP and the UDP server that hands out one peer per remote address.  Ported from
// Godot core/io/packet_peer_udp.cpp (PacketPeerUDP) and core/io/udp_server.cpp (UDPServer), only the
// parts a connected datagram peer needs (the transport under ct::DtlsPeer, dtls.hpp).  Non-blocking,
// poll-driven: nothing here waits.
// Differences from Godot: the UdpSocket has no connect(), so a connected peer filters the datagrams of
// other senders itself (what a connected socket does in the kernel); the packet queue is a ct::Deque
// capped at 65536 bytes instead of a RingBuffer; there is no SO_REUSEADDR on the server socket (the bind
// of ct::UdpSocket opens and binds in one call).

#include "deque.hpp"
#include "ptr.hpp"
#include "socket.hpp"
#include "vector.hpp"

namespace ct
{
    // Godot Error values used by the UDP and DTLS peers.
    enum class NetResult
    {
        Ok,
        Failed,
        Busy,
        InvalidParameter,
        Unconfigured,
        Unavailable,
        AlreadyInUse,
        OutOfMemory,
        ConnectionError,
        CantCreate,
        Bug
    };

    class UdpServer;

    // PacketPeerUDP
    class UdpPeer
    {
    public:
        enum
        {
            QueueCapacity = 65536,
            PacketBufferSize = 65536
        };

        UdpPeer() : sock_(&own_), server_(nullptr), connected_(false), blocking_(true), queued_bytes_(0) {}
        ~UdpPeer() { close(); }
        UdpPeer(const UdpPeer &) = delete;
        UdpPeer &operator=(const UdpPeer &) = delete;

        // PacketPeerUDP::set_blocking_mode
        void set_blocking_mode(bool enable) noexcept { blocking_ = enable; }

        // PacketPeerUDP::connect_to_host
        NetResult connect_to_host(const Address &host)
        {
            if (server_) return NetResult::AlreadyInUse;
            if (!host.valid() || host.port() == 0) return NetResult::InvalidParameter;
            if (!own_.valid())
            {
                Address any;
                if (!Address::parse(host.is_v6() ? "::" : "0.0.0.0", 0, any) || !own_.bind(any)) return NetResult::CantCreate;
                own_.set_nonblocking(true);
            }
            connected_ = true;
            peer_addr_ = host;
            packet_addr_ = host;
            queue_.clear();
            queued_bytes_ = 0;
            return NetResult::Ok;
        }

        // PacketPeerUDP::connect_shared_socket
        NetResult connect_shared_socket(UdpSocket *sock, const Address &addr, UdpServer *server)
        {
            server_ = server;
            connected_ = true;
            sock_ = sock;
            peer_addr_ = addr;
            packet_addr_ = addr;
            return NetResult::Ok;
        }

        // PacketPeerUDP::disconnect_shared_socket
        void disconnect_shared_socket()
        {
            server_ = nullptr;
            sock_ = &own_;
            close();
        }

        // PacketPeerUDP::is_socket_connected
        bool is_socket_connected() const noexcept { return connected_; }

        // PacketPeerUDP::close
        inline void close();

        // PacketPeerUDP::get_available_packet_count
        int get_available_packet_count()
        {
            if (poll_socket() != NetResult::Ok) return -1;
            return static_cast<int>(queue_.size());
        }

        // PacketPeerUDP::get_packet
        NetResult get_packet(const uint8_t **buffer, int &buffer_size)
        {
            const NetResult err = poll_socket();
            if (err != NetResult::Ok) return err;
            if (queue_.empty()) return NetResult::Unavailable;
            Packet &front = queue_.front();
            current_.swap(front.data);
            packet_addr_ = front.addr;
            queued_bytes_ -= current_.size() + 24;
            queue_.pop_front();
            *buffer = current_.data();
            buffer_size = static_cast<int>(current_.size());
            return NetResult::Ok;
        }

        // PacketPeerUDP::put_packet
        NetResult put_packet(const uint8_t *buffer, int size)
        {
            if (!peer_addr_.valid()) return NetResult::Unconfigured;
            if (!sock_->valid()) return NetResult::Unconfigured;
            do
            {
                const long sent = sock_->send_to(buffer, static_cast<std::size_t>(size), peer_addr_);
                if (sent < 0)
                {
                    if (!sock_->would_block()) return NetResult::Failed;
                    if (!blocking_) return NetResult::Busy;
                    continue;
                }
                return NetResult::Ok;
            } while (true);
        }

        // PacketPeerUDP::store_packet
        NetResult store_packet(const Address &from, const uint8_t *buffer, int size)
        {
            if (QueueCapacity - queued_bytes_ < static_cast<std::size_t>(size) + 24) return NetResult::OutOfMemory;
            Packet p;
            p.addr = from;
            p.data.resize(static_cast<std::size_t>(size));
            if (size) std::memcpy(p.data.data(), buffer, static_cast<std::size_t>(size));
            queue_.push_back(detail::move(p));
            queued_bytes_ += static_cast<std::size_t>(size) + 24;
            return NetResult::Ok;
        }

        // PacketPeerUDP::get_packet_address, get_packet_port
        const Address &get_packet_address() const noexcept { return packet_addr_; }
        uint16_t get_packet_port() const noexcept { return packet_addr_.port(); }
        const Address &get_peer_address() const noexcept { return peer_addr_; }

        // PacketPeerUDP::get_local_port
        uint16_t get_local_port() const noexcept { return sock_->local_address().port(); }

    private:
        struct Packet
        {
            Address addr;
            Vector<uint8_t> data;
        };

        // PacketPeerUDP::_poll
        NetResult poll_socket()
        {
            if (!sock_->valid()) return NetResult::Failed;
            if (server_) return NetResult::Ok;
            if (recv_buffer_.empty()) recv_buffer_.resize(PacketBufferSize);
            while (true)
            {
                Address from;
                const long n = sock_->recv_from(recv_buffer_.data(), recv_buffer_.size(), &from);
                if (n < 0)
                {
                    if (sock_->would_block()) break;
                    return NetResult::Failed;
                }
                if (connected_ && from != peer_addr_) continue;
                store_packet(from, recv_buffer_.data(), static_cast<int>(n));
            }
            return NetResult::Ok;
        }

        UdpSocket own_;
        UdpSocket *sock_;
        UdpServer *server_;
        bool connected_;
        bool blocking_;
        Address peer_addr_;
        Address packet_addr_;
        Deque<Packet> queue_;
        std::size_t queued_bytes_;
        Vector<uint8_t> current_;
        Vector<uint8_t> recv_buffer_;
    };

    // UDPServer
    class UdpServer
    {
    public:
        UdpServer() : max_pending_(16) {}
        ~UdpServer() { stop(); }
        UdpServer(const UdpServer &) = delete;
        UdpServer &operator=(const UdpServer &) = delete;

        // UDPServer::listen
        NetResult listen(const Address &bind_address)
        {
            if (sock_.valid()) return NetResult::AlreadyInUse;
            if (!bind_address.valid()) return NetResult::InvalidParameter;
            if (!sock_.bind(bind_address)) return NetResult::CantCreate;
            sock_.set_nonblocking(true);
            return NetResult::Ok;
        }

        // UDPServer::poll
        NetResult poll()
        {
            if (!sock_.valid()) return NetResult::Unconfigured;
            if (recv_buffer_.empty()) recv_buffer_.resize(UdpPeer::PacketBufferSize);
            while (true)
            {
                Address from;
                const long n = sock_.recv_from(recv_buffer_.data(), recv_buffer_.size(), &from);
                if (n < 0)
                {
                    if (sock_.would_block()) break;
                    return NetResult::Failed;
                }
                UdpPeer *peer = find_peer(from);
                if (!peer) peer = find_pending(from);
                if (peer)
                {
                    peer->store_packet(from, recv_buffer_.data(), static_cast<int>(n));
                }
                else
                {
                    if (static_cast<int>(pending_.size()) >= max_pending_) continue;
                    Rc<UdpPeer> created = make_rc<UdpPeer>();
                    created->connect_shared_socket(&sock_, from, this);
                    created->store_packet(from, recv_buffer_.data(), static_cast<int>(n));
                    pending_.push_back(created);
                }
            }
            return NetResult::Ok;
        }

        // UDPServer::get_local_port
        uint16_t get_local_port() const noexcept { return sock_.local_address().port(); }

        // UDPServer::is_listening
        bool is_listening() const noexcept { return sock_.valid(); }

        // UDPServer::is_connection_available
        bool is_connection_available() const noexcept { return sock_.valid() && !pending_.empty(); }

        // UDPServer::set_max_pending_connections, get_max_pending_connections
        void set_max_pending_connections(int max) noexcept { if (max >= 0) max_pending_ = max; }
        int get_max_pending_connections() const noexcept { return max_pending_; }

        // UDPServer::take_connection
        Rc<UdpPeer> take_connection()
        {
            Rc<UdpPeer> conn;
            if (!is_connection_available()) return conn;
            conn = pending_[0];
            pending_.erase(pending_.begin());
            peers_.push_back(conn.get());
            return conn;
        }

        // UDPServer::remove_peer
        void remove_peer(const Address &addr)
        {
            for (std::size_t i = 0; i < peers_.size(); ++i)
            {
                if (peers_[i]->get_peer_address() == addr)
                {
                    peers_.erase(peers_.begin() + i);
                    return;
                }
            }
        }

        // UDPServer::stop
        void stop()
        {
            sock_.close();
            for (std::size_t i = 0; i < peers_.size(); ++i) peers_[i]->disconnect_shared_socket();
            for (std::size_t i = 0; i < pending_.size(); ++i) pending_[i]->disconnect_shared_socket();
            peers_.clear();
            pending_.clear();
        }

    private:
        UdpPeer *find_peer(const Address &addr) const
        {
            for (std::size_t i = 0; i < peers_.size(); ++i) if (peers_[i]->get_peer_address() == addr) return peers_[i];
            return nullptr;
        }
        UdpPeer *find_pending(const Address &addr) const
        {
            for (std::size_t i = 0; i < pending_.size(); ++i) if (pending_[i]->get_peer_address() == addr) return pending_[i].get();
            return nullptr;
        }

        UdpSocket sock_;
        Vector<UdpPeer *> peers_;
        Vector<Rc<UdpPeer>> pending_;
        int max_pending_;
        Vector<uint8_t> recv_buffer_;
    };

    inline void UdpPeer::close()
    {
        if (server_)
        {
            server_->remove_peer(peer_addr_);
            server_ = nullptr;
            sock_ = &own_;
        }
        else
        {
            sock_->close();
        }
        queue_.clear();
        queued_bytes_ = 0;
        connected_ = false;
    }
}
