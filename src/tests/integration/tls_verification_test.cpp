// TLS client certificate verification, against an in-process TLS server
// whose certificates are generated with OpenSSL for each test run (nothing
// is checked into the repository).
#include <gtest/gtest.h>

#ifdef DRYAD_HAS_TLS

#include "dryad/compiler/interpreter.h"
#include "dryad/compiler/lexer.h"
#include "dryad/compiler/parser.h"
#include <arpa/inet.h>
#include <atomic>
#include <cstdio>
#include <netinet/in.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

using namespace dryad;

namespace {

// A key and a self-signed certificate for CN=localhost with the subject
// alternative names DNS:localhost and IP:127.0.0.1.
struct TestCertificate {
    EVP_PKEY* key = nullptr;
    X509* cert = nullptr;
    std::string pem_path;

    explicit TestCertificate(const std::string& name) {
        key = EVP_EC_gen("P-256");
        cert = X509_new();
        X509_set_version(cert, 2);
        ASN1_INTEGER_set(X509_get_serialNumber(cert), 1);
        X509_gmtime_adj(X509_getm_notBefore(cert), -60);
        X509_gmtime_adj(X509_getm_notAfter(cert), 3600);
        X509_set_pubkey(cert, key);
        X509_NAME* subject = X509_get_subject_name(cert);
        X509_NAME_add_entry_by_txt(subject, "CN", MBSTRING_ASC,
                                   reinterpret_cast<const unsigned char*>("localhost"), -1, -1, 0);
        X509_set_issuer_name(cert, subject);
        add_extension(NID_subject_alt_name, "DNS:localhost,IP:127.0.0.1");
        add_extension(NID_basic_constraints, "critical,CA:TRUE");
        X509_sign(cert, key, EVP_sha256());

        pem_path = testing::TempDir() + "dryad_tls_" + name + "_" + std::to_string(::getpid()) + ".pem";
        FILE* file = std::fopen(pem_path.c_str(), "w");
        PEM_write_X509(file, cert);
        std::fclose(file);
    }

    ~TestCertificate() {
        std::remove(pem_path.c_str());
        X509_free(cert);
        EVP_PKEY_free(key);
    }

    void add_extension(int nid, const char* value) {
        X509V3_CTX ctx;
        X509V3_set_ctx_nodb(&ctx);
        X509V3_set_ctx(&ctx, cert, cert, nullptr, nullptr, 0);
        X509_EXTENSION* ext = X509V3_EXT_conf_nid(nullptr, &ctx, nid, value);
        X509_add_ext(cert, ext, -1);
        X509_EXTENSION_free(ext);
    }
};

// Accepts one TLS connection on 127.0.0.1, sends "hello" and closes.
class TlsServer {
public:
    explicit TlsServer(const TestCertificate& certificate) {
        ctx_ = SSL_CTX_new(TLS_server_method());
        SSL_CTX_use_certificate(ctx_, certificate.cert);
        SSL_CTX_use_PrivateKey(ctx_, certificate.key);
        fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        int yes = 1;
        ::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t len = sizeof(addr);
        ::bind(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
        ::getsockname(fd_, reinterpret_cast<sockaddr*>(&addr), &len);
        ::listen(fd_, 1);
        port_ = ntohs(addr.sin_port);
        thread_ = std::thread([this]() {
            int client = ::accept(fd_, nullptr, nullptr);
            if (client < 0) {
                return;
            }
            SSL* ssl = SSL_new(ctx_);
            SSL_set_fd(ssl, client);
            if (SSL_accept(ssl) == 1) {
                SSL_write(ssl, "hello", 5);
                SSL_shutdown(ssl);
            }
            SSL_free(ssl);
            ::close(client);
        });
    }

    ~TlsServer() {
        ::shutdown(fd_, SHUT_RDWR);
        thread_.join();
        ::close(fd_);
        SSL_CTX_free(ctx_);
    }

    int port() const { return port_; }

private:
    SSL_CTX* ctx_ = nullptr;
    int fd_ = -1;
    int port_ = 0;
    std::thread thread_;
};

// Connects to the server as `host` with `options` (Dryad statements that set
// up a variable `options`, or "let options = null;") and returns what the
// script reports: the received text, or the error.
std::string connect_with(int port, const std::string& host, const std::string& options) {
    const std::string source =
        "import { TcpClient_Connect } from \"@std/net/tcp_client\";\n"
        "import { TlsStream_Connect, TlsOptions } from \"@std/net/tls_stream\";\n"
        "import { Buffer_New, Buffer_Slice, Buffer_AsString } from \"@std/buffers/buffer\";\n"
        "let result = \"\";\n"
        "let client = TcpClient_Connect(\"127.0.0.1\", " + std::to_string(port) + ");\n" +
        options + "\n"
        "let stream = TlsStream_Connect(client._socket._fd, \"" + host + "\", options);\n"
        "if (__runtime_value_kind(stream) == \"string\") {\n"
        "    result = stream;\n"
        "} else {\n"
        "    let buf = Buffer_New(16);\n"
        "    let n = stream.read(buf, 0, 16);\n"
        "    result = Buffer_AsString(Buffer_Slice(buf, 0, n));\n"
        "    stream.close();\n"
        "}\n"
        "client.close();\n";
    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto program = parser.parse();
    Interpreter interpreter;
    interpreter.set_stdlib_root(DRYAD_STDLIB_DIR);
    interpreter.set_network_allowed(true);
    interpreter.execute(program.get());
    return interpreter.global_env()->get("result").to_string();
}

std::string trusting(const TestCertificate& ca) {
    return "let options = new TlsOptions();\noptions.caFile = \"" + ca.pem_path + "\";";
}

const char* kDefaults = "let options = null;";

bool starts_with(const std::string& text, const std::string& prefix) {
    return text.compare(0, prefix.size(), prefix) == 0;
}

} // namespace

TEST(TlsVerificationTest, RejectsAnUntrustedCertificateByDefault) {
    TestCertificate server_cert("untrusted");
    TlsServer server(server_cert);
    const std::string result = connect_with(server.port(), "localhost", kDefaults);
    EXPECT_TRUE(starts_with(result, "TLS handshake failed: certificate verify failed: self")) << result;
}

TEST(TlsVerificationTest, AcceptsACertificateFromTheGivenCa) {
    TestCertificate server_cert("trusted");
    TlsServer server(server_cert);
    EXPECT_EQ(connect_with(server.port(), "localhost", trusting(server_cert)), "hello");
}

TEST(TlsVerificationTest, ChecksIpAddressesAgainstTheCertificate) {
    TestCertificate server_cert("ip");
    TlsServer server(server_cert);
    EXPECT_EQ(connect_with(server.port(), "127.0.0.1", trusting(server_cert)), "hello");
}

TEST(TlsVerificationTest, RejectsAHostTheCertificateDoesNotName) {
    TestCertificate server_cert("wronghost");
    TlsServer server(server_cert);
    const std::string result = connect_with(server.port(), "db.example.test", trusting(server_cert));
    EXPECT_EQ(result, "TLS handshake failed: certificate verify failed: hostname mismatch");
}

TEST(TlsVerificationTest, RejectsACertificateFromAnotherCa) {
    TestCertificate server_cert("server");
    TestCertificate other_ca("other");
    TlsServer server(server_cert);
    const std::string result = connect_with(server.port(), "localhost", trusting(other_ca));
    EXPECT_TRUE(starts_with(result, "TLS handshake failed: certificate verify failed: self")) << result;
}

TEST(TlsVerificationTest, CheckHostnameFalseOnlyChecksTheChain) {
    TestCertificate server_cert("chainonly");
    TlsServer server(server_cert);
    EXPECT_EQ(connect_with(server.port(), "db.example.test",
                           trusting(server_cert) + "\noptions.checkHostname = false;"),
              "hello");
    TlsServer second(server_cert);
    const std::string untrusted = connect_with(second.port(), "db.example.test",
                                               "let options = new TlsOptions();\noptions.checkHostname = false;");
    EXPECT_TRUE(starts_with(untrusted, "TLS handshake failed: certificate verify failed")) << untrusted;
}

TEST(TlsVerificationTest, VerifyFalseAcceptsAnyCertificate) {
    TestCertificate server_cert("noverify");
    TlsServer server(server_cert);
    EXPECT_EQ(connect_with(server.port(), "anything.invalid",
                           "let options = new TlsOptions();\noptions.verify = false;"),
              "hello");
}

TEST(TlsVerificationTest, ReportsAMissingCaFile) {
    TestCertificate server_cert("missingca");
    TlsServer server(server_cert);
    const std::string result = connect_with(server.port(), "localhost",
                                            "let options = new TlsOptions();\noptions.caFile = \"/nonexistent/ca.pem\";");
    EXPECT_EQ(result, "TLS handshake failed: Cannot load CA certificates from /nonexistent/ca.pem");
}

TEST(TlsVerificationTest, RejectsInvalidOptions) {
    TestCertificate server_cert("badoptions");
    TlsServer server(server_cert);
    EXPECT_EQ(connect_with(server.port(), "localhost", "let options = 5;"),
              "options must be a TlsOptions (or null for the defaults)");
    TlsServer second(server_cert);
    EXPECT_EQ(connect_with(second.port(), "localhost",
                           "let options = new TlsOptions();\noptions.verify = \"yes\";"),
              "TlsOptions.verify and checkHostname must be booleans");
    TlsServer third(server_cert);
    EXPECT_EQ(connect_with(third.port(), "localhost",
                           "let options = new TlsOptions();\noptions.caFile = \"\";"),
              "TlsOptions.caFile must be a file path or null");
}

#endif // DRYAD_HAS_TLS
