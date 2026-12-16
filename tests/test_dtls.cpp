#include <ct/dtls.hpp>
#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#if defined(CT_TLS_MBEDTLS)

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

namespace
{
    using ct::Address;
    using ct::DtlsCertificate;
    using ct::DtlsKey;
    using ct::DtlsOptions;
    using ct::DtlsPeer;
    using ct::DtlsServer;
    using ct::NetResult;
    using ct::Rc;
    using ct::UdpPeer;
    using ct::UdpServer;
    using ct::UdpSocket;

    struct Identity
    {
        Rc<DtlsKey> key;
        Rc<DtlsCertificate> cert;
    };

    Identity make_identity(const char *name)
    {
        Identity id;
        ct::String error;
        id.key = DtlsKey::generate_rsa(2048, &error);
        EXPECT_TRUE(static_cast<bool>(id.key)) << error.c_str();
        if (!id.key) return id;
        id.cert = DtlsCertificate::generate_self_signed(*id.key, name, "20200101000000", "20400101000000", &error);
        EXPECT_TRUE(static_cast<bool>(id.cert)) << error.c_str();
        return id;
    }

    const Identity &server_identity()
    {
        static const Identity id = make_identity("CN=localhost,O=ct,C=PT");
        return id;
    }

    const Identity &other_identity()
    {
        static const Identity id = make_identity("CN=localhost,O=other,C=PT");
        return id;
    }

    Address local(uint16_t port)
    {
        Address a;
        Address::parse("127.0.0.1", port, a);
        return a;
    }

    template <class F>
    bool pump_until(F &&step_and_check, int timeout_ms = 8000)
    {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        while (std::chrono::steady_clock::now() < end)
        {
            if (step_and_check()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return step_and_check();
    }

    struct TestServer
    {
        UdpServer udp;
        DtlsServer dtls;
        ct::Vector<Rc<DtlsPeer>> peers;
        int failed_accepts = 0;
        int last_failed_code = 0;
        Address address;

        bool start(const Identity &id)
        {
            if (udp.listen(local(0)) != NetResult::Ok) return false;
            address = local(udp.get_local_port());
            return dtls.setup(DtlsOptions::server(id.key, id.cert)) == NetResult::Ok;
        }

        void step()
        {
            udp.poll();
            while (udp.is_connection_available())
            {
                Rc<UdpPeer> raw = udp.take_connection();
                Rc<DtlsPeer> peer = dtls.take_connection(raw);
                if (peer->get_status() == DtlsPeer::Handshaking) peers.push_back(peer);
                else
                {
                    ++failed_accepts;
                    last_failed_code = peer->last_error_code();
                }
            }
            for (std::size_t i = 0; i < peers.size(); ++i) peers[i]->poll();
        }

        int count(DtlsPeer::Status status) const
        {
            int n = 0;
            for (std::size_t i = 0; i < peers.size(); ++i) if (peers[i]->get_status() == status) ++n;
            return n;
        }
    };

    struct TestClient
    {
        Rc<UdpPeer> udp;
        DtlsPeer peer;

        NetResult start(const Address &server, Rc<DtlsOptions> options, const char *host = "localhost")
        {
            udp = ct::make_rc<UdpPeer>();
            if (udp->connect_to_host(server) != NetResult::Ok) return NetResult::Failed;
            return peer.connect_to_peer(udp, host, options);
        }
    };

    struct Tap
    {
        UdpSocket sock;
        Address server;
        Address client;
        bool has_client = false;
        std::vector<std::string> to_server;
        std::vector<std::string> to_client;
        char buffer[65536];

        bool start(const Address &target)
        {
            server = target;
            if (!sock.bind(local(0))) return false;
            return sock.set_nonblocking(true);
        }
        Address address() const { return local(sock.local_address().port()); }
        void step()
        {
            for (;;)
            {
                Address from;
                const long n = sock.recv_from(buffer, sizeof(buffer), &from);
                if (n < 0) break;
                if (from == server)
                {
                    to_client.emplace_back(buffer, static_cast<std::size_t>(n));
                    if (has_client) sock.send_to(buffer, static_cast<std::size_t>(n), client);
                }
                else
                {
                    client = from;
                    has_client = true;
                    to_server.emplace_back(buffer, static_cast<std::size_t>(n));
                    sock.send_to(buffer, static_cast<std::size_t>(n), server);
                }
            }
        }
    };

    bool receive(DtlsPeer &peer, std::string &out)
    {
        if (peer.get_available_packet_count() == 0) return false;
        const uint8_t *data = nullptr;
        int size = 0;
        if (peer.get_packet(&data, size) != NetResult::Ok || size <= 0) return false;
        out.assign(reinterpret_cast<const char *>(data), static_cast<std::size_t>(size));
        return true;
    }

    std::string pattern(std::size_t n, int seed)
    {
        std::string s(n, '\0');
        for (std::size_t i = 0; i < n; ++i) s[i] = static_cast<char>('a' + (i * 7 + static_cast<std::size_t>(seed)) % 26);
        return s;
    }

    bool contains(const std::string &haystack, const std::string &needle) { return haystack.find(needle) != std::string::npos; }

    DtlsPeer *connected_server_peer(TestServer &server, std::size_t i) { return i < server.peers.size() ? server.peers[i].get() : nullptr; }
}

TEST(Dtls, KeyAndCertificateRoundTripThroughPem)
{
    const Identity &id = server_identity();
    ASSERT_TRUE(static_cast<bool>(id.key));
    ASSERT_TRUE(static_cast<bool>(id.cert));
    EXPECT_EQ(id.key->key_size(), 2048u);
    EXPECT_FALSE(id.key->is_public_only());

    const ct::String key_pem = id.key->save_to_string(false);
    EXPECT_TRUE(key_pem.starts_with("-----BEGIN RSA PRIVATE KEY-----"));
    DtlsKey loaded;
    ct::String error;
    ASSERT_TRUE(loaded.load_from_string(key_pem, false, &error)) << error.c_str();
    EXPECT_EQ(loaded.key_size(), 2048u);
    EXPECT_EQ(loaded.save_to_string(false), key_pem);

    const ct::String pub_pem = id.key->save_to_string(true);
    EXPECT_TRUE(pub_pem.starts_with("-----BEGIN PUBLIC KEY-----"));
    DtlsKey pub;
    ASSERT_TRUE(pub.load_from_string(pub_pem, true, &error)) << error.c_str();
    EXPECT_TRUE(pub.is_public_only());
    EXPECT_TRUE(pub.save_to_string(false, &error).empty());

    const ct::String cert_pem = id.cert->save_to_string();
    EXPECT_TRUE(cert_pem.starts_with("-----BEGIN CERTIFICATE-----"));
    DtlsCertificate cert;
    ASSERT_TRUE(cert.load_from_string(cert_pem, &error)) << error.c_str();
    EXPECT_EQ(cert.save_to_string(), cert_pem);

    Rc<DtlsKey> ec = DtlsKey::generate(PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1), 256, &error);
    ASSERT_TRUE(static_cast<bool>(ec)) << error.c_str();
    Rc<DtlsCertificate> ec_cert = DtlsCertificate::generate_self_signed(*ec, "CN=localhost", "20200101000000", "20400101000000", &error);
    EXPECT_TRUE(static_cast<bool>(ec_cert)) << error.c_str();
}

TEST(Dtls, HandshakeAndPacketsBothWaysForTwoClients)
{
    TestServer server;
    ASSERT_TRUE(server.start(server_identity()));
    Rc<DtlsOptions> options = DtlsOptions::client(server_identity().cert);

    TestClient a, b;
    ASSERT_EQ(a.start(server.address, options), NetResult::Ok);
    ASSERT_EQ(b.start(server.address, options), NetResult::Ok);
    EXPECT_EQ(a.peer.get_status(), DtlsPeer::Handshaking);

    const bool connected = pump_until([&]
    {
        server.step();
        a.peer.poll();
        b.peer.poll();
        return a.peer.get_status() == DtlsPeer::Connected && b.peer.get_status() == DtlsPeer::Connected && server.count(DtlsPeer::Connected) == 2;
    });
    ASSERT_TRUE(connected) << a.peer.last_error() << " / " << b.peer.last_error();
    EXPECT_GE(server.failed_accepts, 2);
    EXPECT_EQ(server.last_failed_code, MBEDTLS_ERR_SSL_HELLO_VERIFY_REQUIRED);

    const std::string from_a = "hello from a";
    const std::string from_b = "hello from b";
    ASSERT_EQ(a.peer.put_packet(reinterpret_cast<const uint8_t *>(from_a.data()), static_cast<int>(from_a.size())), NetResult::Ok);
    ASSERT_EQ(b.peer.put_packet(reinterpret_cast<const uint8_t *>(from_b.data()), static_cast<int>(from_b.size())), NetResult::Ok);

    std::vector<std::string> got_by_server;
    ASSERT_TRUE(pump_until([&]
    {
        server.step();
        for (std::size_t i = 0; i < server.peers.size(); ++i)
        {
            std::string packet;
            if (receive(*server.peers[i], packet)) got_by_server.push_back(packet);
        }
        return got_by_server.size() == 2;
    }));
    EXPECT_TRUE((got_by_server[0] == from_a && got_by_server[1] == from_b) || (got_by_server[0] == from_b && got_by_server[1] == from_a));

    const std::string reply = "reply to everyone";
    for (std::size_t i = 0; i < server.peers.size(); ++i)
        ASSERT_EQ(server.peers[i]->put_packet(reinterpret_cast<const uint8_t *>(reply.data()), static_cast<int>(reply.size())), NetResult::Ok);
    std::string got_a, got_b;
    ASSERT_TRUE(pump_until([&]
    {
        server.step();
        a.peer.poll();
        b.peer.poll();
        if (got_a.empty()) receive(a.peer, got_a);
        if (got_b.empty()) receive(b.peer, got_b);
        return !got_a.empty() && !got_b.empty();
    }));
    EXPECT_EQ(got_a, reply);
    EXPECT_EQ(got_b, reply);
}

TEST(Dtls, PacketsLargerThanOneKilobyteAndOrderedBursts)
{
    TestServer server;
    ASSERT_TRUE(server.start(server_identity()));
    TestClient c;
    ASSERT_EQ(c.start(server.address, DtlsOptions::client(server_identity().cert)), NetResult::Ok);
    ASSERT_TRUE(pump_until([&]
    {
        server.step();
        c.peer.poll();
        return c.peer.get_status() == DtlsPeer::Connected && server.count(DtlsPeer::Connected) == 1;
    }));

    const std::string big = pattern(3000, 1);
    const std::string huge = pattern(9000, 2);
    ASSERT_EQ(c.peer.put_packet(reinterpret_cast<const uint8_t *>(big.data()), static_cast<int>(big.size())), NetResult::Ok);
    ASSERT_EQ(c.peer.put_packet(reinterpret_cast<const uint8_t *>(huge.data()), static_cast<int>(huge.size())), NetResult::Ok);
    std::vector<std::string> got;
    ASSERT_TRUE(pump_until([&]
    {
        server.step();
        std::string packet;
        if (receive(*server.peers[0], packet)) got.push_back(packet);
        return got.size() == 2;
    }));
    EXPECT_EQ(got[0], big);
    EXPECT_EQ(got[1], huge);

    const std::string back = pattern(2500, 3);
    ASSERT_EQ(server.peers[0]->put_packet(reinterpret_cast<const uint8_t *>(back.data()), static_cast<int>(back.size())), NetResult::Ok);
    std::string got_back;
    ASSERT_TRUE(pump_until([&]
    {
        server.step();
        c.peer.poll();
        return receive(c.peer, got_back);
    }));
    EXPECT_EQ(got_back, back);

    std::vector<std::string> burst;
    for (int i = 0; i < 20; ++i)
    {
        const std::string packet = "packet-" + std::to_string(i);
        ASSERT_EQ(c.peer.put_packet(reinterpret_cast<const uint8_t *>(packet.data()), static_cast<int>(packet.size())), NetResult::Ok);
    }
    ASSERT_TRUE(pump_until([&]
    {
        server.step();
        std::string packet;
        if (receive(*server.peers[0], packet)) burst.push_back(packet);
        return burst.size() == 20;
    }));
    for (int i = 0; i < 20; ++i) EXPECT_EQ(burst[static_cast<std::size_t>(i)], "packet-" + std::to_string(i));
}

TEST(Dtls, WrongPinnedCertificateFailsTheHandshake)
{
    TestServer server;
    ASSERT_TRUE(server.start(server_identity()));
    TestClient c;
    ASSERT_EQ(c.start(server.address, DtlsOptions::client(other_identity().cert)), NetResult::Ok);
    ASSERT_TRUE(pump_until([&]
    {
        server.step();
        c.peer.poll();
        return c.peer.get_status() != DtlsPeer::Handshaking;
    }));
    EXPECT_EQ(c.peer.get_status(), DtlsPeer::Error);
    EXPECT_EQ(c.peer.last_error_code(), MBEDTLS_ERR_X509_CERT_VERIFY_FAILED);
    EXPECT_EQ(server.count(DtlsPeer::Connected), 0);
    std::uint8_t byte = 1;
    EXPECT_EQ(c.peer.put_packet(&byte, 1), NetResult::Unconfigured);
}

TEST(Dtls, HostNameIsCheckedAndCommonNameOverrideFixesIt)
{
    TestServer server;
    ASSERT_TRUE(server.start(server_identity()));

    TestClient wrong;
    ASSERT_EQ(wrong.start(server.address, DtlsOptions::client(server_identity().cert), "not-the-server.example"), NetResult::Ok);
    ASSERT_TRUE(pump_until([&]
    {
        server.step();
        wrong.peer.poll();
        return wrong.peer.get_status() != DtlsPeer::Handshaking;
    }));
    EXPECT_EQ(wrong.peer.get_status(), DtlsPeer::Error);
    EXPECT_EQ(wrong.peer.last_error_code(), MBEDTLS_ERR_X509_CERT_VERIFY_FAILED);

    TestClient fixed;
    ASSERT_EQ(fixed.start(server.address, DtlsOptions::client(server_identity().cert, "localhost"), "not-the-server.example"), NetResult::Ok);
    EXPECT_TRUE(pump_until([&]
    {
        server.step();
        fixed.peer.poll();
        return fixed.peer.get_status() == DtlsPeer::Connected;
    }));
}

TEST(Dtls, UnsafeClientConnectsWithoutVerification)
{
    TestServer server;
    ASSERT_TRUE(server.start(server_identity()));
    TestClient c;
    ASSERT_EQ(c.start(server.address, DtlsOptions::client_unsafe(), "anything.example"), NetResult::Ok);
    EXPECT_TRUE(pump_until([&]
    {
        server.step();
        c.peer.poll();
        return c.peer.get_status() == DtlsPeer::Connected && server.count(DtlsPeer::Connected) == 1;
    }));
}

TEST(Dtls, CloseNotifyIsSeenByTheOtherSide)
{
    TestServer server;
    ASSERT_TRUE(server.start(server_identity()));
    Rc<DtlsOptions> options = DtlsOptions::client(server_identity().cert);
    TestClient a, b;
    ASSERT_EQ(a.start(server.address, options), NetResult::Ok);
    ASSERT_EQ(b.start(server.address, options), NetResult::Ok);
    ASSERT_TRUE(pump_until([&]
    {
        server.step();
        a.peer.poll();
        b.peer.poll();
        return a.peer.get_status() == DtlsPeer::Connected && b.peer.get_status() == DtlsPeer::Connected && server.count(DtlsPeer::Connected) == 2;
    }));

    a.peer.disconnect_from_peer();
    EXPECT_EQ(a.peer.get_status(), DtlsPeer::Disconnected);
    ASSERT_TRUE(pump_until([&]
    {
        server.step();
        b.peer.poll();
        return server.count(DtlsPeer::Disconnected) == 1;
    }));
    EXPECT_EQ(server.count(DtlsPeer::Connected), 1);
    EXPECT_EQ(b.peer.get_status(), DtlsPeer::Connected);

    DtlsPeer *remaining = nullptr;
    for (std::size_t i = 0; i < server.peers.size(); ++i) if (server.peers[i]->get_status() == DtlsPeer::Connected) remaining = server.peers[i].get();
    ASSERT_NE(remaining, nullptr);
    remaining->disconnect_from_peer();
    ASSERT_TRUE(pump_until([&]
    {
        server.step();
        b.peer.poll();
        return b.peer.get_status() == DtlsPeer::Disconnected;
    }));
}

TEST(Dtls, PayloadIsNotPlainTextOnTheWire)
{
    TestServer server;
    ASSERT_TRUE(server.start(server_identity()));
    Tap tap;
    ASSERT_TRUE(tap.start(server.address));

    TestClient c;
    ASSERT_EQ(c.start(tap.address(), DtlsOptions::client(server_identity().cert)), NetResult::Ok);
    ASSERT_TRUE(pump_until([&]
    {
        tap.step();
        server.step();
        c.peer.poll();
        return c.peer.get_status() == DtlsPeer::Connected && server.count(DtlsPeer::Connected) == 1;
    }));

    const std::string secret = "TOP-SECRET-PAYLOAD-0123456789-TOP-SECRET-PAYLOAD";
    const std::string answer = "ANSWER-SECRET-FROM-THE-SERVER-9876543210";
    ASSERT_EQ(c.peer.put_packet(reinterpret_cast<const uint8_t *>(secret.data()), static_cast<int>(secret.size())), NetResult::Ok);
    std::string got;
    ASSERT_TRUE(pump_until([&]
    {
        tap.step();
        server.step();
        return receive(*server.peers[0], got);
    }));
    EXPECT_EQ(got, secret);
    ASSERT_EQ(server.peers[0]->put_packet(reinterpret_cast<const uint8_t *>(answer.data()), static_cast<int>(answer.size())), NetResult::Ok);
    std::string got_answer;
    ASSERT_TRUE(pump_until([&]
    {
        tap.step();
        server.step();
        c.peer.poll();
        return receive(c.peer, got_answer);
    }));
    EXPECT_EQ(got_answer, answer);

    ASSERT_GE(tap.to_server.size(), 4u);
    ASSERT_GE(tap.to_client.size(), 3u);
    for (std::size_t i = 0; i < tap.to_server.size(); ++i)
    {
        EXPECT_FALSE(contains(tap.to_server[i], "TOP-SECRET")) << "datagram " << i;
        EXPECT_FALSE(contains(tap.to_server[i], "SECRET-PAYLOAD")) << "datagram " << i;
    }
    for (std::size_t i = 0; i < tap.to_client.size(); ++i) EXPECT_FALSE(contains(tap.to_client[i], "SECRET-FROM")) << "datagram " << i;

    const std::string &first = tap.to_server.front();
    EXPECT_EQ(static_cast<unsigned char>(first[0]), 22u);
    EXPECT_EQ(static_cast<unsigned char>(first[1]), 0xFEu);
    const std::string &last = tap.to_server.back();
    EXPECT_EQ(static_cast<unsigned char>(last[0]), 23u);
    EXPECT_EQ(static_cast<unsigned char>(last[1]), 0xFEu);
    EXPECT_EQ(static_cast<unsigned char>(last[2]), 0xFDu);
    EXPECT_GT(last.size(), secret.size() + 13u);
    EXPECT_EQ(static_cast<unsigned char>(tap.to_client.back()[0]), 23u);
}

TEST(Dtls, CookieExchangeAndGarbageDatagrams)
{
    TestServer server;
    ASSERT_TRUE(server.start(server_identity()));

    UdpSocket junk;
    ASSERT_TRUE(junk.bind(local(0)));
    const char noise[] = "this is not a dtls record at all";
    ASSERT_GT(junk.send_to(noise, sizeof(noise), server.address), 0);
    ASSERT_TRUE(pump_until([&]
    {
        server.step();
        return server.failed_accepts >= 1;
    }));
    EXPECT_EQ(server.peers.size(), 0u);

    TestClient c;
    ASSERT_EQ(c.start(server.address, DtlsOptions::client(server_identity().cert)), NetResult::Ok);
    const int before = server.failed_accepts;
    ASSERT_TRUE(pump_until([&]
    {
        server.step();
        c.peer.poll();
        return c.peer.get_status() == DtlsPeer::Connected && server.count(DtlsPeer::Connected) == 1;
    }));
    EXPECT_EQ(server.failed_accepts, before + 1);
    EXPECT_EQ(server.last_failed_code, MBEDTLS_ERR_SSL_HELLO_VERIFY_REQUIRED);
    ASSERT_NE(connected_server_peer(server, 0), nullptr);
}

TEST(Dtls, SystemStoreRejectsTheSelfSignedServer)
{
    TestServer server;
    ASSERT_TRUE(server.start(server_identity()));
    TestClient c;
    ASSERT_EQ(c.start(server.address, DtlsOptions::client()), NetResult::Ok);
    ASSERT_TRUE(pump_until([&]
    {
        server.step();
        c.peer.poll();
        return c.peer.get_status() != DtlsPeer::Handshaking;
    }));
    EXPECT_EQ(c.peer.get_status(), DtlsPeer::Error);
    EXPECT_EQ(c.peer.last_error_code(), MBEDTLS_ERR_X509_CERT_VERIFY_FAILED);
    EXPECT_EQ(server.count(DtlsPeer::Connected), 0);
}

TEST(Dtls, UnsafeClientWithAChainStillVerifies)
{
    TestServer server;
    ASSERT_TRUE(server.start(server_identity()));
    TestClient c;
    ASSERT_EQ(c.start(server.address, DtlsOptions::client_unsafe(other_identity().cert)), NetResult::Ok);
    ASSERT_TRUE(pump_until([&]
    {
        server.step();
        c.peer.poll();
        return c.peer.get_status() != DtlsPeer::Handshaking;
    }));
    EXPECT_EQ(c.peer.get_status(), DtlsPeer::Error);
    EXPECT_EQ(c.peer.last_error_code(), MBEDTLS_ERR_X509_CERT_VERIFY_FAILED);
    EXPECT_EQ(server.count(DtlsPeer::Connected), 0);
}

#if !defined(_WIN32)
TEST(Dtls, PrivateKeyFileIsPrivateAndLoadsBack)
{
    const Identity &id = server_identity();
    const char *dir = std::getenv("CT_TEST_TMPDIR");
    const std::string path = std::string(dir ? dir : ".") + "/ct_dtls_test_key.pem";
    const std::string probe = path + ".probe";
    std::remove(path.c_str());
    {
        std::FILE *f = std::fopen(probe.c_str(), "wb");
        ASSERT_NE(f, nullptr);
        std::fclose(f);
        ::chmod(probe.c_str(), 0600);
        struct stat ps;
        ASSERT_EQ(::stat(probe.c_str(), &ps), 0);
        std::remove(probe.c_str());
        if ((ps.st_mode & 0777) != 0600) GTEST_SKIP() << "this file system does not keep file modes (set CT_TEST_TMPDIR to another directory)";
    }
    ct::String error;
    ASSERT_TRUE(id.key->save(path.c_str(), false, &error)) << error.c_str();
    struct stat st;
    ASSERT_EQ(::stat(path.c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777, static_cast<mode_t>(0600));
    DtlsKey loaded;
    EXPECT_TRUE(loaded.load(path.c_str(), false, &error)) << error.c_str();
    EXPECT_EQ(loaded.key_size(), 2048u);
    std::remove(path.c_str());
}
#endif

#endif
