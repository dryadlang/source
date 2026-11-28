#include "dryad/runtime/intrinsics_registry.h"
#include "dryad/runtime/intrinsics.h"
#include "dryad/common/utils.h"
#include <map>
#include <mutex>

#ifdef DRYAD_HAS_TLS
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/x509v3.h>
#include <arpa/inet.h>
#endif

namespace dryad {

namespace {

#ifdef DRYAD_HAS_TLS

class TlsSessionManager {
public:
    int64_t add(SSL* ssl) {
        std::lock_guard<std::mutex> lock(mutex_);
        const int64_t handle = next_handle_++;
        sessions_[handle] = ssl;
        return handle;
    }

    SSL* get(int64_t handle) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = sessions_.find(handle);
        return it == sessions_.end() ? nullptr : it->second;
    }

    void remove(int64_t handle) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = sessions_.find(handle);
        if (it == sessions_.end()) {
            return;
        }
        SSL_shutdown(it->second);
        SSL_free(it->second);
        sessions_.erase(it);
    }

private:
    std::mutex mutex_;
    std::map<int64_t, SSL*> sessions_;
    int64_t next_handle_ = 1;
};

TlsSessionManager& tls_sessions() {
    static TlsSessionManager manager;
    return manager;
}

// Client contexts by trust source: "" is the system trust store, any other
// key is the path of a PEM file with the CA certificates to trust instead.
// Contexts live for the whole process, like the system one always did.
class TlsContexts {
public:
    // The context for `ca_file`, or nullptr with `error` set.
    SSL_CTX* get(const std::string& ca_file, std::string& error) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = contexts_.find(ca_file);
        if (it != contexts_.end()) {
            return it->second;
        }
        SSL_CTX* ctx = SSL_CTX_new(TLS_client_method());
        if (ctx == nullptr) {
            error = "TLS initialization failed";
            return nullptr;
        }
        SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
        const int loaded = ca_file.empty()
            ? SSL_CTX_set_default_verify_paths(ctx)
            : SSL_CTX_load_verify_locations(ctx, ca_file.c_str(), nullptr);
        if (loaded != 1) {
            SSL_CTX_free(ctx);
            error = ca_file.empty()
                ? "Cannot load the system's trusted certificates"
                : "Cannot load CA certificates from " + ca_file;
            return nullptr;
        }
        contexts_[ca_file] = ctx;
        return ctx;
    }

private:
    std::mutex mutex_;
    std::map<std::string, SSL_CTX*> contexts_;
};

TlsContexts& tls_contexts() {
    static TlsContexts contexts;
    return contexts;
}

bool is_ip_address(const std::string& host) {
    unsigned char buffer[sizeof(struct in6_addr)];
    return inet_pton(AF_INET, host.c_str(), buffer) == 1 ||
           inet_pton(AF_INET6, host.c_str(), buffer) == 1;
}

// Why a handshake failed: the certificate check's reason when that is what
// failed, otherwise OpenSSL's first queued error.
std::string handshake_error(SSL* ssl, bool verify) {
    if (verify) {
        const long result = SSL_get_verify_result(ssl);
        if (result != X509_V_OK) {
            return std::string("certificate verify failed: ") +
                   X509_verify_cert_error_string(result);
        }
    }
    const unsigned long code = ERR_peek_error();
    if (code != 0) {
        char text[256];
        ERR_error_string_n(code, text, sizeof(text));
        return text;
    }
    return "the connection was closed during the handshake";
}

void require_network() {
    IntrinsicsRegistry::instance().require_network_access();
}

#endif

} // namespace

void IntrinsicsRegistry::register_tls_intrinsics() {
#ifdef DRYAD_HAS_TLS
    // (fd, host, verify = true, check_host = true, ca_file = "")
    // Returns a session handle, or an error string. With `verify`, the server
    // certificate must chain to a trusted CA (the system's, or `ca_file`'s)
    // and, with `check_host`, match `host` (DNS name or IP address).
    register_intrinsic("syscall.tls_client_handshake", [](const std::vector<Value>& args) -> Value {
        require_network();
        if (args.size() < 2 || !args[0].is_integer() || !args[1].is_string()) {
            throw DryadException("syscall.tls_client_handshake requires (fd, host)");
        }
        const int fd = static_cast<int>(args[0].as_integer());
        const std::string& host = args[1].as_string();
        const bool verify = args.size() < 3 || !args[2].is_boolean() || args[2].as_boolean();
        const bool check_host = args.size() < 4 || !args[3].is_boolean() || args[3].as_boolean();
        const std::string ca_file = (args.size() >= 5 && args[4].is_string()) ? args[4].as_string() : "";

        std::string error;
        SSL_CTX* ctx = tls_contexts().get(ca_file, error);
        if (ctx == nullptr) {
            return Value(error);
        }
        SSL* ssl = SSL_new(ctx);
        if (ssl == nullptr) {
            return Value(std::string("TLS initialization failed"));
        }
        SSL_set_fd(ssl, fd);
        const bool ip = is_ip_address(host);
        if (!ip) {
            // SNI carries DNS names only (RFC 6066).
            SSL_set_tlsext_host_name(ssl, host.c_str());
        }
        if (verify) {
            SSL_set_verify(ssl, SSL_VERIFY_PEER, nullptr);
            if (check_host) {
                X509_VERIFY_PARAM* param = SSL_get0_param(ssl);
                const int set = ip ? X509_VERIFY_PARAM_set1_ip_asc(param, host.c_str())
                                   : X509_VERIFY_PARAM_set1_host(param, host.c_str(), 0);
                if (set != 1) {
                    SSL_free(ssl);
                    return Value(std::string("Invalid host name for certificate check: ") + host);
                }
            }
        } else {
            SSL_set_verify(ssl, SSL_VERIFY_NONE, nullptr);
        }

        ERR_clear_error();
        if (SSL_connect(ssl) != 1) {
            const std::string reason = handshake_error(ssl, verify);
            SSL_free(ssl);
            ERR_clear_error();
            return Value(reason);
        }
        return Value(tls_sessions().add(ssl));
    });

    register_intrinsic("syscall.tls_send_buffer", [](const std::vector<Value>& args) -> Value {
        require_network();
        if (args.size() < 4 || !args[0].is_integer() || !args[1].is_integer() ||
            !args[2].is_integer() || !args[3].is_integer()) {
            throw DryadException("syscall.tls_send_buffer requires (tls_handle, handle, offset, count)");
        }

        SSL* ssl = tls_sessions().get(args[0].as_integer());
        if (ssl == nullptr) {
            return Value(static_cast<int64_t>(-1));
        }

        return MemoryManager::io_buffer(
            args[1].as_integer(), args[2].as_integer(), args[3].as_integer(),
            IoBufferMode::Write,
            [ssl](uint8_t* data, size_t count) -> int64_t {
                int n = SSL_write(ssl, data, static_cast<int>(count));
                return static_cast<int64_t>(n);
            });
    });

    register_intrinsic("syscall.tls_recv_buffer", [](const std::vector<Value>& args) -> Value {
        require_network();
        if (args.size() < 4 || !args[0].is_integer() || !args[1].is_integer() ||
            !args[2].is_integer() || !args[3].is_integer()) {
            throw DryadException("syscall.tls_recv_buffer requires (tls_handle, handle, offset, count)");
        }

        SSL* ssl = tls_sessions().get(args[0].as_integer());
        if (ssl == nullptr) {
            return Value(static_cast<int64_t>(-1));
        }

        return MemoryManager::io_buffer(
            args[1].as_integer(), args[2].as_integer(), args[3].as_integer(),
            IoBufferMode::Read,
            [ssl](uint8_t* data, size_t count) -> int64_t {
                int n = SSL_read(ssl, data, static_cast<int>(count));
                return static_cast<int64_t>(n);
            });
    });

    register_intrinsic("syscall.tls_close", [](const std::vector<Value>& args) -> Value {
        require_network();
        if (args.empty() || !args[0].is_integer()) {
            throw DryadException("syscall.tls_close requires 1 integer argument");
        }
        tls_sessions().remove(args[0].as_integer());
        return Value(static_cast<int64_t>(0));
    });

    register_intrinsic("syscall.tls_available", [](const std::vector<Value>& args) -> Value {
        (void)args;
        return Value(true);
    });
#else
    register_intrinsic("syscall.tls_available", [](const std::vector<Value>& args) -> Value {
        (void)args;
        return Value(false);
    });
#endif
}

} // namespace dryad
