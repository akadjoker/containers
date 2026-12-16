#pragma once

// DTLS (encrypted UDP datagrams) over mbedTLS 3.6, compiled only with CT_TLS_MBEDTLS.  Ported from the
// Godot modules/mbedtls sources: packet_peer_mbed_dtls.cpp (DtlsPeer), dtls_server_mbedtls.cpp
// (DtlsServer), tls_context_mbedtls.cpp (DtlsContext, DtlsCookies) and crypto_mbedtls.cpp (DtlsKey,
// DtlsCertificate, RSA key and self-signed certificate generation), with TLSOptions of core/crypto as
// DtlsOptions.  The transport is ct::UdpPeer (udp_peer.hpp, Godot PacketPeerUDP).  Non-blocking and
// poll-driven like Godot: connect_to_peer/accept_peer start the handshake, poll() carries it on.
// Server side: UdpServer::poll(), UdpServer::take_connection() -> DtlsServer::take_connection(): it is
// normal that the first take_connection of a new client fails (status Error), the HelloVerifyRequest
// with the cookie was sent and the client's second ClientHello arrives as a new pending connection.
// Differences from Godot: no printing (the last mbedTLS error is kept in last_error()), errors of the
// key/certificate functions come back in an optional String, no debug callback, and a datagram larger
// than the BIO read buffer is truncated instead of overflowing it.

#if defined(CT_TLS_MBEDTLS)

#include "tls_backend.hpp"
#include "udp_peer.hpp"

#include <mbedtls/error.h>
#include <mbedtls/pem.h>
#include <mbedtls/pk.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/ssl.h>
#include <mbedtls/ssl_cookie.h>
#include <mbedtls/timing.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

namespace ct
{
    namespace detail
    {
        // godot_mbedtls_random_compat
        inline int dtls_random(void *, unsigned char *output, std::size_t len) { return static_cast<int>(psa_generate_random(output, len)); }

        inline psa_status_t dtls_psa_init() noexcept
        {
            static const psa_status_t status = psa_crypto_init();
            return status;
        }

        // One exact-size buffer (no regrowth that would leave freed copies of a private key), NUL terminated.
        inline bool dtls_read_file(const char *path, Vector<char> &out)
        {
            out.clear();
            std::FILE *f = std::fopen(path, "rb");
            if (!f) return false;
            bool ok = std::fseek(f, 0, SEEK_END) == 0;
            const long size = ok ? std::ftell(f) : -1;
            ok = ok && size >= 0 && std::fseek(f, 0, SEEK_SET) == 0;
            if (ok)
            {
                out.resize(static_cast<std::size_t>(size) + 1);
                ok = std::fread(out.data(), 1, static_cast<std::size_t>(size), f) == static_cast<std::size_t>(size);
                out[static_cast<std::size_t>(size)] = '\0';
                if (!ok) mbedtls_platform_zeroize(out.data(), out.size());
            }
            std::fclose(f);
            return ok;
        }

        // Private key files are created with mode 0600 on POSIX.
        inline std::FILE *dtls_open_private(const char *path)
        {
#if defined(_WIN32)
            return std::fopen(path, "wb");
#else
            const int fd = ::open(path, O_CREAT | O_TRUNC | O_WRONLY, 0600);
            if (fd < 0) return nullptr;
            ::fchmod(fd, 0600);
            std::FILE *f = ::fdopen(fd, "wb");
            if (!f) ::close(fd);
            return f;
#endif
        }

        inline void dtls_set_error(String *error, const char *text, int rc = 0)
        {
            if (!error) return;
            char line[240];
            if (rc)
            {
                char reason[120];
                mbedtls_strerror(rc, reason, sizeof(reason));
                std::snprintf(line, sizeof(line), "%s: %s (%d)", text, reason, rc);
            }
            else std::snprintf(line, sizeof(line), "%s", text);
            *error = line;
        }
    }

    // CryptoKeyMbedTLS
    class DtlsKey
    {
    public:
        DtlsKey() noexcept : slot_(PSA_KEY_ID_NULL), type_(PSA_KEY_TYPE_NONE), size_(0), public_only_(true) {}
        ~DtlsKey() { clear(); }
        DtlsKey(const DtlsKey &) = delete;
        DtlsKey &operator=(const DtlsKey &) = delete;

        // CryptoKeyMbedTLS::generate
        static Rc<DtlsKey> generate(psa_key_type_t type, std::size_t size, String *error = nullptr)
        {
            if (detail::dtls_psa_init() != PSA_SUCCESS) { detail::dtls_set_error(error, "psa_crypto_init failed"); return Rc<DtlsKey>(); }
            psa_key_id_t slot = PSA_KEY_ID_NULL;
            psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
            psa_set_key_type(&attr, type);
            psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_EXPORT | PSA_KEY_USAGE_COPY);
            psa_set_key_bits(&attr, size);
            const int ret = psa_generate_key(&attr, &slot);
            if (ret != 0) { detail::dtls_set_error(error, "psa_generate_key failed", ret); return Rc<DtlsKey>(); }
            Rc<DtlsKey> out = make_rc<DtlsKey>();
            out->public_only_ = false;
            out->slot_ = slot;
            out->type_ = type;
            out->size_ = size;
            return out;
        }

        // CryptoMbedTLS::generate_rsa
        static Rc<DtlsKey> generate_rsa(int bits, String *error = nullptr) { return generate(PSA_KEY_TYPE_RSA_KEY_PAIR, static_cast<std::size_t>(bits), error); }

        psa_key_id_t key_id() const noexcept { return slot_; }
        psa_key_type_t key_type() const noexcept { return type_; }
        std::size_t key_size() const noexcept { return size_; }
        bool is_public_only() const noexcept { return public_only_; }

        // CryptoKeyMbedTLS::load
        bool load(const char *path, bool public_only, String *error = nullptr)
        {
            Vector<char> data;
            if (!detail::dtls_read_file(path, data)) { detail::dtls_set_error(error, "cannot open the key file"); return false; }
            const int ret = parse_key(reinterpret_cast<const unsigned char *>(data.data()), data.size(), public_only);
            mbedtls_platform_zeroize(data.data(), data.size());
            if (ret) { detail::dtls_set_error(error, "error parsing key", ret); return false; }
            public_only_ = public_only;
            return true;
        }

        // CryptoKeyMbedTLS::save
        bool save(const char *path, bool public_only, String *error = nullptr)
        {
            if (public_only_ && !public_only) { detail::dtls_set_error(error, "the key only has the public part, cannot save as a private key"); return false; }
            String pem = save_to_string(public_only, error);
            if (pem.empty()) return false;
            std::FILE *f = public_only ? std::fopen(path, "wb") : detail::dtls_open_private(path);
            if (!f) { detail::dtls_set_error(error, "cannot save the key file"); mbedtls_platform_zeroize(pem.data(), pem.size()); return false; }
            const bool ok = std::fwrite(pem.data(), 1, pem.size(), f) == pem.size();
            std::fclose(f);
            mbedtls_platform_zeroize(pem.data(), pem.size());
            if (!ok) detail::dtls_set_error(error, "error writing the key file");
            return ok;
        }

        // CryptoKeyMbedTLS::load_from_string
        bool load_from_string(StringView pem, bool public_only, String *error = nullptr)
        {
            String text(pem);
            const int ret = parse_key(reinterpret_cast<const unsigned char *>(text.c_str()), text.size() + 1, public_only);
            mbedtls_platform_zeroize(text.data(), text.size());
            if (ret) { detail::dtls_set_error(error, "error parsing key", ret); return false; }
            public_only_ = public_only;
            return true;
        }

        // CryptoKeyMbedTLS::save_to_string (empty when it fails)
        String save_to_string(bool public_only, String *error = nullptr) const
        {
            if (public_only_ && !public_only) { detail::dtls_set_error(error, "the key only has the public part, cannot save as a private key"); return String(); }
            mbedtls_pk_context ctx;
            mbedtls_pk_init(&ctx);
            int ret = 0;
            if (public_only) ret = mbedtls_pk_copy_public_from_psa(slot_, &ctx);
            else ret = mbedtls_pk_copy_from_psa(slot_, &ctx);
            if (ret)
            {
                mbedtls_pk_free(&ctx);
                detail::dtls_set_error(error, "failed to import key", ret);
                return String();
            }
            unsigned char w[16000];
            std::memset(w, 0, sizeof(w));
            if (public_only) ret = mbedtls_pk_write_pubkey_pem(&ctx, w, sizeof(w));
            else ret = mbedtls_pk_write_key_pem(&ctx, w, sizeof(w));
            mbedtls_pk_free(&ctx);
            if (ret != 0)
            {
                mbedtls_platform_zeroize(w, sizeof(w));
                detail::dtls_set_error(error, "error saving key", ret);
                return String();
            }
            String s(reinterpret_cast<const char *>(w));
            mbedtls_platform_zeroize(w, sizeof(w));
            return s;
        }

    private:
        // CryptoKeyMbedTLS::_clear
        void clear() noexcept
        {
            if (slot_ != PSA_KEY_ID_NULL) psa_destroy_key(slot_);
            slot_ = PSA_KEY_ID_NULL;
            type_ = PSA_KEY_TYPE_NONE;
            size_ = 0;
        }

        // CryptoKeyMbedTLS::_parse_key
        int parse_key(const unsigned char *buf, std::size_t size, bool public_only)
        {
            clear();
            if (detail::dtls_psa_init() != PSA_SUCCESS) return PSA_ERROR_GENERIC_ERROR;
            psa_key_usage_t flags = PSA_KEY_USAGE_VERIFY_HASH;
            mbedtls_pk_context ctx;
            mbedtls_pk_init(&ctx);
            int ret = -1;
            if (public_only) ret = mbedtls_pk_parse_public_key(&ctx, buf, size);
            else
            {
                flags = PSA_KEY_USAGE_SIGN_HASH;
                ret = mbedtls_pk_parse_key(&ctx, buf, size, nullptr, 0, detail::dtls_random, nullptr);
            }
            if (ret)
            {
                mbedtls_pk_free(&ctx);
                return ret;
            }
            psa_key_attributes_t import_attr = PSA_KEY_ATTRIBUTES_INIT;
            ret = mbedtls_pk_get_psa_attributes(&ctx, flags, &import_attr);
            if (ret)
            {
                mbedtls_pk_free(&ctx);
                return ret;
            }
            type_ = psa_get_key_type(&import_attr);
            size_ = psa_get_key_bits(&import_attr);
            psa_reset_key_attributes(&import_attr);

            psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
            psa_set_key_type(&attr, type_);
            psa_set_key_bits(&attr, size_);
            psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_EXPORT | PSA_KEY_USAGE_COPY);
            ret = mbedtls_pk_import_into_psa(&ctx, &attr, &slot_);
            mbedtls_pk_free(&ctx);
            if (ret != PSA_SUCCESS) clear();
            return ret;
        }

        psa_key_id_t slot_;
        psa_key_type_t type_;
        std::size_t size_;
        bool public_only_;
    };

    // X509CertificateMbedTLS
    class DtlsCertificate
    {
    public:
        DtlsCertificate() noexcept : locks_(0) { mbedtls_x509_crt_init(&cert_); }
        ~DtlsCertificate() { mbedtls_x509_crt_free(&cert_); }
        DtlsCertificate(const DtlsCertificate &) = delete;
        DtlsCertificate &operator=(const DtlsCertificate &) = delete;

        mbedtls_x509_crt *context() noexcept { return &cert_; }
        const mbedtls_x509_crt *context() const noexcept { return &cert_; }

        void lock() noexcept { ++locks_; }
        void unlock() noexcept { --locks_; }

        // X509CertificateMbedTLS::load
        bool load(const char *path, String *error = nullptr)
        {
            if (locks_) { detail::dtls_set_error(error, "certificate is already in use"); return false; }
            Vector<char> data;
            if (!detail::dtls_read_file(path, data)) { detail::dtls_set_error(error, "cannot open the certificate file"); return false; }
            return parse(reinterpret_cast<const unsigned char *>(data.data()), data.size(), error);
        }

        // X509CertificateMbedTLS::load_from_memory
        bool load_from_memory(const uint8_t *buffer, std::size_t len, String *error = nullptr)
        {
            if (locks_) { detail::dtls_set_error(error, "certificate is already in use"); return false; }
            return parse(buffer, len, error);
        }

        // X509CertificateMbedTLS::load_from_string
        bool load_from_string(StringView pem, String *error = nullptr)
        {
            if (locks_) { detail::dtls_set_error(error, "certificate is already in use"); return false; }
            String text(pem);
            return parse(reinterpret_cast<const unsigned char *>(text.c_str()), text.size() + 1, error);
        }

        // X509CertificateMbedTLS::save_to_string (empty when there is no Base-64 data)
        String save_to_string(String *error = nullptr) const
        {
            String buffer;
            const mbedtls_x509_crt *crt = &cert_;
            while (crt)
            {
                unsigned char w[4096];
                std::size_t wrote = 0;
                const int ret = mbedtls_pem_write_buffer("-----BEGIN CERTIFICATE-----\n", "-----END CERTIFICATE-----\n", crt->raw.p, crt->raw.len, w, sizeof(w), &wrote);
                if (ret != 0 || wrote == 0)
                {
                    detail::dtls_set_error(error, "error saving the certificate", ret);
                    return String();
                }
                buffer.append(reinterpret_cast<const char *>(w), wrote - 1);
                crt = crt->next;
            }
            if (buffer.size() <= 54) return String();
            return buffer;
        }

        // X509CertificateMbedTLS::save
        bool save(const char *path, String *error = nullptr) const
        {
            const String pem = save_to_string(error);
            if (pem.empty()) return false;
            std::FILE *f = std::fopen(path, "wb");
            if (!f) { detail::dtls_set_error(error, "cannot save the certificate file"); return false; }
            const bool ok = std::fwrite(pem.data(), 1, pem.size(), f) == pem.size();
            std::fclose(f);
            if (!ok) detail::dtls_set_error(error, "error writing the certificate file");
            return ok;
        }

        // CryptoMbedTLS::generate_self_signed_certificate (names as "CN=localhost,O=ct,C=PT", dates as "20260101000000")
        static Rc<DtlsCertificate> generate_self_signed(const DtlsKey &key, const char *issuer_name, const char *not_before, const char *not_after, String *error = nullptr)
        {
            if (detail::dtls_psa_init() != PSA_SUCCESS) { detail::dtls_set_error(error, "psa_crypto_init failed"); return Rc<DtlsCertificate>(); }
            if (key.key_id() == PSA_KEY_ID_NULL || key.is_public_only()) { detail::dtls_set_error(error, "invalid private key argument"); return Rc<DtlsCertificate>(); }

            uint8_t rand_serial[20] = {};
            int ret = static_cast<int>(psa_generate_random(rand_serial, sizeof(rand_serial)));
            if (ret) { detail::dtls_set_error(error, "psa_generate_random failed", ret); return Rc<DtlsCertificate>(); }

            mbedtls_pk_context ctx;
            mbedtls_pk_init(&ctx);
            ret = mbedtls_pk_copy_from_psa(key.key_id(), &ctx);
            if (ret)
            {
                mbedtls_pk_free(&ctx);
                detail::dtls_set_error(error, "failed to import private key", ret);
                return Rc<DtlsCertificate>();
            }

            mbedtls_x509write_cert crt;
            mbedtls_x509write_crt_init(&crt);
            mbedtls_x509write_crt_set_subject_key(&crt, &ctx);
            mbedtls_x509write_crt_set_issuer_key(&crt, &ctx);
            mbedtls_x509write_crt_set_subject_name(&crt, issuer_name);
            mbedtls_x509write_crt_set_issuer_name(&crt, issuer_name);
            mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
            mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
            mbedtls_x509write_crt_set_serial_raw(&crt, rand_serial, sizeof(rand_serial));
            mbedtls_x509write_crt_set_validity(&crt, not_before, not_after);
            mbedtls_x509write_crt_set_basic_constraints(&crt, 1, 0);

            unsigned char buf[4096];
            std::memset(buf, 0, sizeof(buf));
            ret = mbedtls_x509write_crt_pem(&crt, buf, sizeof(buf), detail::dtls_random, nullptr);
            mbedtls_x509write_crt_free(&crt);
            mbedtls_pk_free(&ctx);
            if (ret != 0) { detail::dtls_set_error(error, "failed to generate certificate", ret); return Rc<DtlsCertificate>(); }
            buf[sizeof(buf) - 1] = '\0';

            Rc<DtlsCertificate> out = make_rc<DtlsCertificate>();
            if (!out->load_from_memory(buf, std::strlen(reinterpret_cast<char *>(buf)) + 1, error)) return Rc<DtlsCertificate>();
            return out;
        }

        // CryptoMbedTLS::get_default_certificates / load_default_certificates (system store; empty when there is none)
        static DtlsCertificate &default_certificates()
        {
            static DtlsCertificate certs;
            static const bool loaded = load_system(certs);
            (void)loaded;
            return certs;
        }

    private:
        static bool load_system(DtlsCertificate &certs)
        {
            char reason[200] = "";
            auto sink = [&](const char *data, std::size_t size) -> bool { return mbedtls_x509_crt_parse(&certs.cert_, reinterpret_cast<const unsigned char *>(data), size) >= 0; };
            return detail::SystemCaStore::load(TlsConfig(), sink, reason, sizeof(reason));
        }

        bool parse(const unsigned char *buffer, std::size_t len, String *error)
        {
            const int ret = mbedtls_x509_crt_parse(&cert_, buffer, len);
            if (ret < 0) { detail::dtls_set_error(error, "error parsing X509 certificates", ret); return false; }
            return true;
        }

        mbedtls_x509_crt cert_;
        int locks_;
    };

    // TLSOptions
    class DtlsOptions
    {
    public:
        enum Mode
        {
            ModeClient = 0,
            ModeClientUnsafe = 1,
            ModeServer = 2
        };

        DtlsOptions() : mode_(ModeClient) {}

        // TLSOptions::client (verifies against trusted_chain, the system store when it is null, and the host name or common_name_override)
        static Rc<DtlsOptions> client(Rc<DtlsCertificate> trusted_chain = Rc<DtlsCertificate>(), const char *common_name_override = "")
        {
            Rc<DtlsOptions> opts = make_rc<DtlsOptions>();
            opts->mode_ = ModeClient;
            opts->trusted_ca_chain_ = trusted_chain;
            opts->common_name_ = common_name_override;
            return opts;
        }

        // TLSOptions::client_unsafe (no verification when trusted_chain is null)
        static Rc<DtlsOptions> client_unsafe(Rc<DtlsCertificate> trusted_chain = Rc<DtlsCertificate>())
        {
            Rc<DtlsOptions> opts = make_rc<DtlsOptions>();
            opts->mode_ = ModeClientUnsafe;
            opts->trusted_ca_chain_ = trusted_chain;
            return opts;
        }

        // TLSOptions::server
        static Rc<DtlsOptions> server(Rc<DtlsKey> own_key, Rc<DtlsCertificate> own_certificate)
        {
            Rc<DtlsOptions> opts = make_rc<DtlsOptions>();
            opts->mode_ = ModeServer;
            opts->own_certificate_ = own_certificate;
            opts->private_key_ = own_key;
            return opts;
        }

        const String &common_name_override() const noexcept { return common_name_; }
        const Rc<DtlsCertificate> &trusted_ca_chain() const noexcept { return trusted_ca_chain_; }
        const Rc<DtlsCertificate> &own_certificate() const noexcept { return own_certificate_; }
        const Rc<DtlsKey> &private_key() const noexcept { return private_key_; }
        bool is_server() const noexcept { return mode_ == ModeServer; }
        bool is_unsafe_client() const noexcept { return mode_ == ModeClientUnsafe; }

    private:
        Mode mode_;
        String common_name_;
        Rc<DtlsCertificate> trusted_ca_chain_;
        Rc<DtlsCertificate> own_certificate_;
        Rc<DtlsKey> private_key_;
    };

    // CookieContextMbedTLS
    class DtlsCookies
    {
    public:
        DtlsCookies() noexcept : inited_(false) {}
        ~DtlsCookies() { clear(); }
        DtlsCookies(const DtlsCookies &) = delete;
        DtlsCookies &operator=(const DtlsCookies &) = delete;

        bool inited() const noexcept { return inited_; }
        mbedtls_ssl_cookie_ctx *context() noexcept { return &cookie_ctx_; }

        // CookieContextMbedTLS::setup
        NetResult setup()
        {
            if (inited_) return NetResult::AlreadyInUse;
            if (detail::dtls_psa_init() != PSA_SUCCESS) return NetResult::Failed;
            mbedtls_ssl_cookie_init(&cookie_ctx_);
            inited_ = true;
            const int ret = mbedtls_ssl_cookie_setup(&cookie_ctx_, detail::dtls_random, nullptr);
            if (ret != 0)
            {
                clear();
                return NetResult::Failed;
            }
            return NetResult::Ok;
        }

        // CookieContextMbedTLS::clear
        void clear()
        {
            if (!inited_) return;
            mbedtls_ssl_cookie_free(&cookie_ctx_);
            inited_ = false;
        }

    private:
        bool inited_;
        mbedtls_ssl_cookie_ctx cookie_ctx_;
    };

    // TLSContextMbedTLS
    class DtlsContext
    {
    public:
        DtlsContext() noexcept : inited_(false) { error_[0] = '\0'; }
        ~DtlsContext() { clear(); }
        DtlsContext(const DtlsContext &) = delete;
        DtlsContext &operator=(const DtlsContext &) = delete;

        const char *last_error() const noexcept { return error_; }

        // TLSContextMbedTLS::init_server
        NetResult init_server(int transport, const Rc<DtlsOptions> &options, Rc<DtlsCookies> cookies = Rc<DtlsCookies>())
        {
            if (!options || !options->is_server()) return NetResult::InvalidParameter;

            Rc<DtlsKey> pkey = options->private_key();
            certs_ = options->own_certificate();
            if (!pkey || !certs_) { certs_.reset(); return NetResult::InvalidParameter; }

            NetResult err = setup(MBEDTLS_SSL_IS_SERVER, transport, MBEDTLS_SSL_VERIFY_NONE);
            if (err != NetResult::Ok) return err;

            certs_->lock();

            int ret = mbedtls_pk_copy_from_psa(pkey->key_id(), &pk_);
            if (ret != 0)
            {
                clear();
                note(NetResult::InvalidParameter, "failed to import key", ret);
                return NetResult::InvalidParameter;
            }
            ret = mbedtls_ssl_conf_own_cert(&conf_, certs_->context(), &pk_);
            if (ret != 0)
            {
                clear();
                note(NetResult::InvalidParameter, "invalid cert/key combination", ret);
                return NetResult::InvalidParameter;
            }
            if (certs_->context()->next) mbedtls_ssl_conf_ca_chain(&conf_, certs_->context()->next, nullptr);
            if (transport == MBEDTLS_SSL_TRANSPORT_DATAGRAM)
            {
                if (!cookies || !cookies->inited())
                {
                    clear();
                    return NetResult::Bug;
                }
                cookies_ = cookies;
                mbedtls_ssl_conf_dtls_cookies(&conf_, mbedtls_ssl_cookie_write, mbedtls_ssl_cookie_check, cookies_->context());
            }

            mbedtls_ssl_setup(&tls_, &conf_);
            return NetResult::Ok;
        }

        // TLSContextMbedTLS::init_client
        NetResult init_client(int transport, const String &hostname, const Rc<DtlsOptions> &options)
        {
            if (!options || options->is_server()) return NetResult::InvalidParameter;

            int authmode = MBEDTLS_SSL_VERIFY_REQUIRED;
            const bool unsafe = options->is_unsafe_client();
            if (unsafe && !options->trusted_ca_chain()) authmode = MBEDTLS_SSL_VERIFY_NONE;

            NetResult err = setup(MBEDTLS_SSL_IS_CLIENT, transport, authmode);
            if (err != NetResult::Ok) return err;

            if (unsafe) mbedtls_ssl_set_hostname(&tls_, nullptr);
            else
            {
                String cn = options->common_name_override();
                if (cn.empty()) cn = hostname;
                mbedtls_ssl_set_hostname(&tls_, cn.c_str());
            }

            mbedtls_x509_crt *cas = nullptr;
            if (options->trusted_ca_chain())
            {
                certs_ = options->trusted_ca_chain();
                certs_->lock();
                cas = certs_->context();
            }
            else cas = DtlsCertificate::default_certificates().context();

            mbedtls_ssl_conf_ca_chain(&conf_, cas, nullptr);
            mbedtls_ssl_setup(&tls_, &conf_);
            return NetResult::Ok;
        }

        // TLSContextMbedTLS::clear
        void clear()
        {
            if (!inited_) return;
            mbedtls_ssl_free(&tls_);
            mbedtls_ssl_config_free(&conf_);
            mbedtls_pk_free(&pk_);
            if (certs_) certs_->unlock();
            certs_.reset();
            cookies_.reset();
            inited_ = false;
        }

        // TLSContextMbedTLS::get_context
        mbedtls_ssl_context *context() noexcept { return inited_ ? &tls_ : nullptr; }
        const mbedtls_ssl_context *context() const noexcept { return inited_ ? &tls_ : nullptr; }

    private:
        // TLSContextMbedTLS::_setup
        NetResult setup(int endpoint, int transport, int authmode)
        {
            if (inited_) return NetResult::AlreadyInUse;
            if (detail::dtls_psa_init() != PSA_SUCCESS) { note(NetResult::Failed, "psa_crypto_init failed", 0); return NetResult::Failed; }

            mbedtls_ssl_init(&tls_);
            mbedtls_ssl_config_init(&conf_);
            mbedtls_pk_init(&pk_);
            inited_ = true;

            const int ret = mbedtls_ssl_config_defaults(&conf_, endpoint, transport, MBEDTLS_SSL_PRESET_DEFAULT);
            if (ret != 0)
            {
                clear();
                note(NetResult::Failed, "mbedtls_ssl_config_defaults failed", ret);
                return NetResult::Failed;
            }
            mbedtls_ssl_conf_authmode(&conf_, authmode);
            mbedtls_ssl_conf_rng(&conf_, detail::dtls_random, nullptr);
            return NetResult::Ok;
        }

        void note(NetResult, const char *text, int rc)
        {
            if (rc)
            {
                char reason[120];
                mbedtls_strerror(rc, reason, sizeof(reason));
                std::snprintf(error_, sizeof(error_), "%s: %s (%d)", text, reason, rc);
            }
            else std::snprintf(error_, sizeof(error_), "%s", text);
        }

        bool inited_;
        mbedtls_pk_context pk_;
        Rc<DtlsCertificate> certs_;
        Rc<DtlsCookies> cookies_;
        mbedtls_ssl_context tls_;
        mbedtls_ssl_config conf_;
        char error_[240];
    };

    // PacketPeerMbedDTLS
    class DtlsPeer
    {
    public:
        enum Status
        {
            Disconnected,
            Handshaking,
            Connected,
            Error,
            ErrorHostnameMismatch
        };

        enum
        {
            PacketBufferSize = 65536
        };

        DtlsPeer() : status_(Disconnected), last_error_code_(0)
        {
            std::memset(&timer_, 0, sizeof(timer_));
            last_error_[0] = '\0';
            packet_buffer_.resize(PacketBufferSize);
        }
        ~DtlsPeer() { disconnect_from_peer(); }
        DtlsPeer(const DtlsPeer &) = delete;
        DtlsPeer &operator=(const DtlsPeer &) = delete;

        Status get_status() const noexcept { return status_; }
        int last_error_code() const noexcept { return last_error_code_; }
        const char *last_error() const noexcept { return last_error_; }

        // PacketPeerMbedDTLS::connect_to_peer
        NetResult connect_to_peer(Rc<UdpPeer> base, const String &hostname, Rc<DtlsOptions> options = Rc<DtlsOptions>())
        {
            if (!base || !base->is_socket_connected()) return NetResult::InvalidParameter;

            NetResult err = tls_ctx_.init_client(MBEDTLS_SSL_TRANSPORT_DATAGRAM, hostname, options ? options : DtlsOptions::client());
            if (err != NetResult::Ok)
            {
                std::snprintf(last_error_, sizeof(last_error_), "%s", tls_ctx_.last_error());
                return err;
            }

            base_ = base;

            mbedtls_ssl_set_bio(tls_ctx_.context(), this, bio_send, bio_recv, nullptr);
            mbedtls_ssl_set_timer_cb(tls_ctx_.context(), &timer_, mbedtls_timing_set_delay, mbedtls_timing_get_delay);

            status_ = Handshaking;

            if (do_handshake() != NetResult::Ok)
            {
                status_ = ErrorHostnameMismatch;
                return NetResult::Failed;
            }

            return NetResult::Ok;
        }

        // PacketPeerMbedDTLS::accept_peer
        NetResult accept_peer(Rc<UdpPeer> base, Rc<DtlsOptions> options, Rc<DtlsCookies> cookies = Rc<DtlsCookies>())
        {
            if (!base || !base->is_socket_connected()) return NetResult::InvalidParameter;

            NetResult err = tls_ctx_.init_server(MBEDTLS_SSL_TRANSPORT_DATAGRAM, options, cookies);
            if (err != NetResult::Ok)
            {
                std::snprintf(last_error_, sizeof(last_error_), "%s", tls_ctx_.last_error());
                return err;
            }

            base_ = base;
            base_->set_blocking_mode(false);

            mbedtls_ssl_session_reset(tls_ctx_.context());

            int ret = set_cookie();
            if (ret != 0)
            {
                cleanup();
                note_error(ret);
                return NetResult::Failed;
            }

            mbedtls_ssl_set_bio(tls_ctx_.context(), this, bio_send, bio_recv, nullptr);
            mbedtls_ssl_set_timer_cb(tls_ctx_.context(), &timer_, mbedtls_timing_set_delay, mbedtls_timing_get_delay);

            status_ = Handshaking;

            if (do_handshake() != NetResult::Ok)
            {
                status_ = Error;
                return NetResult::Failed;
            }

            return NetResult::Ok;
        }

        // PacketPeerMbedDTLS::poll
        void poll()
        {
            if (status_ == Handshaking)
            {
                do_handshake();
                return;
            }
            else if (status_ != Connected) return;

            if (!base_) return;

            const int ret = mbedtls_ssl_read(tls_ctx_.context(), nullptr, 0);

            if (ret < 0 && ret != MBEDTLS_ERR_SSL_WANT_READ && ret != MBEDTLS_ERR_SSL_WANT_WRITE)
            {
                if (ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) disconnect_from_peer();
                else
                {
                    cleanup();
                    status_ = Error;
                    note_error(ret);
                }
            }
        }

        // PacketPeerMbedDTLS::put_packet
        NetResult put_packet(const uint8_t *buffer, int bytes)
        {
            if (status_ != Connected) return NetResult::Unconfigured;

            if (bytes == 0) return NetResult::Ok;

            const int ret = mbedtls_ssl_write(tls_ctx_.context(), buffer, static_cast<std::size_t>(bytes));
            if (ret <= 0 && ret != MBEDTLS_ERR_SSL_WANT_READ && ret != MBEDTLS_ERR_SSL_WANT_WRITE)
            {
                note_error(ret);
                cleanup();
                return NetResult::ConnectionError;
            }

            return NetResult::Ok;
        }

        // PacketPeerMbedDTLS::get_packet (bytes is 0 when no packet is there yet)
        NetResult get_packet(const uint8_t **buffer, int &bytes)
        {
            if (status_ != Connected) return NetResult::Unconfigured;

            bytes = 0;

            int ret = mbedtls_ssl_read(tls_ctx_.context(), packet_buffer_.data(), PacketBufferSize);
            if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) ret = 0;
            else if (ret <= 0)
            {
                if (ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) disconnect_from_peer();
                else
                {
                    cleanup();
                    status_ = Error;
                    note_error(ret);
                }
                return NetResult::ConnectionError;
            }
            *buffer = packet_buffer_.data();
            bytes = ret;

            return NetResult::Ok;
        }

        // PacketPeerMbedDTLS::get_available_packet_count
        int get_available_packet_count() const
        {
            if (status_ != Connected) return 0;

            return mbedtls_ssl_get_bytes_avail(tls_ctx_.context()) > 0 ? 1 : 0;
        }

        // PacketPeerMbedDTLS::get_max_packet_size (512 of the UDP peer in Godot minus the 24 bytes of the DTLS header; put_packet does not enforce it)
        int get_max_packet_size() const noexcept { return 488; }

        // PacketPeerMbedDTLS::disconnect_from_peer
        void disconnect_from_peer()
        {
            if (status_ != Connected && status_ != Handshaking) return;

            if (status_ == Connected)
            {
                int ret = 0;
                do ret = mbedtls_ssl_close_notify(tls_ctx_.context());
                while (ret == MBEDTLS_ERR_SSL_WANT_WRITE);
            }

            cleanup();
        }

    private:
        // PacketPeerMbedDTLS::bio_send
        static int bio_send(void *ctx, const unsigned char *buf, std::size_t len)
        {
            if (buf == nullptr || len == 0) return 0;

            DtlsPeer *sp = static_cast<DtlsPeer *>(ctx);
            if (!sp) return 0;

            const NetResult err = sp->base_->put_packet(static_cast<const uint8_t *>(buf), static_cast<int>(len));
            if (err == NetResult::Busy) return MBEDTLS_ERR_SSL_WANT_WRITE;
            else if (err != NetResult::Ok) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
            return static_cast<int>(len);
        }

        // PacketPeerMbedDTLS::bio_recv
        static int bio_recv(void *ctx, unsigned char *buf, std::size_t len)
        {
            if (buf == nullptr || len == 0) return 0;

            DtlsPeer *sp = static_cast<DtlsPeer *>(ctx);
            if (!sp) return 0;

            const int pc = sp->base_->get_available_packet_count();
            if (pc == 0) return MBEDTLS_ERR_SSL_WANT_READ;
            else if (pc < 0) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;

            const uint8_t *buffer;
            int buffer_size = 0;
            const NetResult err = sp->base_->get_packet(&buffer, buffer_size);
            if (err != NetResult::Ok) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
            if (static_cast<std::size_t>(buffer_size) > len) buffer_size = static_cast<int>(len);
            std::memcpy(buf, buffer, static_cast<std::size_t>(buffer_size));
            return buffer_size;
        }

        // PacketPeerMbedDTLS::_cleanup
        void cleanup()
        {
            tls_ctx_.clear();
            base_.reset();
            status_ = Disconnected;
        }

        // PacketPeerMbedDTLS::_set_cookie
        int set_cookie()
        {
            uint8_t client_id[18];
            uint8_t ipv6[16];
            base_->get_packet_address().ipv6_bytes(ipv6);
            const uint16_t port = base_->get_packet_port();
            std::memcpy(client_id, ipv6, 16);
            std::memcpy(&client_id[16], reinterpret_cast<const uint8_t *>(&port), 2);
            return mbedtls_ssl_set_client_transport_id(tls_ctx_.context(), client_id, 18);
        }

        // PacketPeerMbedDTLS::_do_handshake
        NetResult do_handshake()
        {
            int ret = 0;
            while ((ret = mbedtls_ssl_handshake(tls_ctx_.context())) != 0)
            {
                if (ret != MBEDTLS_ERR_SSL_WANT_READ && ret != MBEDTLS_ERR_SSL_WANT_WRITE)
                {
                    last_error_code_ = ret;
                    if (ret != MBEDTLS_ERR_SSL_HELLO_VERIFY_REQUIRED) note_error(ret);
                    cleanup();
                    status_ = Error;
                    return NetResult::Failed;
                }
                return NetResult::Ok;
            }

            status_ = Connected;
            return NetResult::Ok;
        }

        // TLSContextMbedTLS::print_mbedtls_error
        void note_error(int ret)
        {
            last_error_code_ = ret;
            mbedtls_strerror(ret, last_error_, sizeof(last_error_));
        }

        Status status_;
        Rc<UdpPeer> base_;
        DtlsContext tls_ctx_;
        mbedtls_timing_delay_context timer_;
        Vector<uint8_t> packet_buffer_;
        int last_error_code_;
        char last_error_[240];
    };

    // DTLSServerMbedTLS
    class DtlsServer
    {
    public:
        DtlsServer() : cookies_(make_rc<DtlsCookies>()) {}
        ~DtlsServer() { stop(); }
        DtlsServer(const DtlsServer &) = delete;
        DtlsServer &operator=(const DtlsServer &) = delete;

        // DTLSServerMbedTLS::setup
        NetResult setup(Rc<DtlsOptions> options)
        {
            if (!options || !options->is_server()) return NetResult::InvalidParameter;
            if (cookies_->setup() != NetResult::Ok) return NetResult::AlreadyInUse;
            tls_options_ = options;
            return NetResult::Ok;
        }

        // DTLSServerMbedTLS::stop
        void stop() { cookies_->clear(); }

        // DTLSServerMbedTLS::take_connection
        Rc<DtlsPeer> take_connection(Rc<UdpPeer> udp_peer)
        {
            Rc<DtlsPeer> out;

            if (!tls_options_) return out;
            if (!udp_peer) return out;

            out = make_rc<DtlsPeer>();
            out->accept_peer(udp_peer, tls_options_, cookies_);
            return out;
        }

    private:
        Rc<DtlsOptions> tls_options_;
        Rc<DtlsCookies> cookies_;
    };
}

#endif
