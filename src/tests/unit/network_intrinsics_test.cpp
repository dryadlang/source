#include <gtest/gtest.h>
#include "dryad/runtime/intrinsics_registry.h"
#include "dryad/runtime/intrinsics.h"
#include "dryad/common/utils.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <thread>
#include <atomic>

using namespace dryad;

namespace {

class NetworkIntrinsicsTest : public ::testing::Test {
protected:
    void SetUp() override {
        IntrinsicsRegistry::instance().register_all();
        IntrinsicsRegistry::instance().set_network_allowed(true);
    }
};

Value call(const std::string& name, const std::vector<Value>& args) {
    return IntrinsicsRegistry::instance().call(name, args);
}

int64_t as_int(const Value& value) {
    return value.as_integer();
}

Value iv(int64_t n) {
    return Value(n);
}

void close_fd(int64_t fd) {
    if (fd >= 0) {
        ::close(static_cast<int>(fd));
    }
}

} // namespace

TEST_F(NetworkIntrinsicsTest, NetworkDeniedByDefault) {
    IntrinsicsRegistry::instance().set_network_allowed(false);
    EXPECT_THROW(call("syscall.socket", {iv(2), iv(1), iv(0)}), DryadException);
    IntrinsicsRegistry::instance().set_network_allowed(true);
}

TEST_F(NetworkIntrinsicsTest, SocketIntrinsicRegistered) {
    EXPECT_TRUE(IntrinsicsRegistry::instance().has("syscall.socket"));
    EXPECT_TRUE(IntrinsicsRegistry::instance().has("syscall.bind"));
    EXPECT_TRUE(IntrinsicsRegistry::instance().has("syscall.send_buffer"));
    EXPECT_TRUE(IntrinsicsRegistry::instance().has("syscall.getsockname"));
}

TEST_F(NetworkIntrinsicsTest, BindHostPortAndEphemeralPort) {
    int64_t fd = as_int(call("syscall.socket", {iv(AF_INET), iv(SOCK_STREAM), iv(0)}));
    ASSERT_GE(fd, 0);

    EXPECT_EQ(as_int(call("syscall.set_reuseaddr", {iv(fd), Value(true)})), 0);
    EXPECT_EQ(as_int(call("syscall.bind", {iv(fd), Value("127.0.0.1"), iv(0)})), 0);

    int64_t port = as_int(call("syscall.getsockname", {iv(fd)}));
    EXPECT_GT(port, 0);

    close_fd(fd);
}

TEST_F(NetworkIntrinsicsTest, TcpLoopbackSendRecvBuffer) {
    std::atomic<bool> server_ready{false};
    std::atomic<int64_t> bound_port{0};
    int64_t server_fd = -1;

    std::thread server([&]() {
        server_fd = as_int(call("syscall.socket", {iv(AF_INET), iv(SOCK_STREAM), iv(0)}));
        ASSERT_GE(server_fd, 0);
        call("syscall.set_reuseaddr", {iv(server_fd), Value(true)});
        ASSERT_EQ(as_int(call("syscall.bind", {iv(server_fd), Value("127.0.0.1"), iv(0)})), 0);

        bound_port = as_int(call("syscall.getsockname", {iv(server_fd)}));
        ASSERT_GT(bound_port.load(), 0);
        ASSERT_EQ(as_int(call("syscall.listen", {iv(server_fd), iv(4)})), 0);
        server_ready = true;

        int64_t client_fd = as_int(call("syscall.accept", {iv(server_fd)}));
        ASSERT_GE(client_fd, 0);

        int64_t handle = as_int(MemoryManager::alloc_bytes(32));
        ASSERT_GE(handle, 0);
        int64_t nbytes = as_int(call("syscall.recv_buffer", {iv(client_fd), iv(handle), iv(0), iv(32)}));
        EXPECT_GT(nbytes, 0);
        call("syscall.send_buffer", {iv(client_fd), iv(handle), iv(0), iv(nbytes)});
        MemoryManager::free_bytes(handle);
        close_fd(client_fd);
    });

    while (!server_ready) {
        std::this_thread::yield();
    }

    int64_t client_fd = as_int(call("syscall.socket", {iv(AF_INET), iv(SOCK_STREAM), iv(0)}));
    ASSERT_GE(client_fd, 0);
    EXPECT_EQ(as_int(call("syscall.connect", {iv(client_fd), Value("127.0.0.1"), iv(bound_port.load())})), 0);

    EXPECT_EQ(as_int(call("syscall.send", {iv(client_fd), Value(std::string("ping"))})), 4);

    int64_t handle = as_int(MemoryManager::alloc_bytes(32));
    ASSERT_GE(handle, 0);
    int64_t nbytes = as_int(call("syscall.recv_buffer", {iv(client_fd), iv(handle), iv(0), iv(32)}));
    EXPECT_EQ(nbytes, 4);

    std::string response = MemoryManager::bytes_to_string(handle, 0, nbytes).as_string();
    EXPECT_EQ(response, "ping");
    MemoryManager::free_bytes(handle);

    close_fd(client_fd);
    server.join();
    close_fd(server_fd);
}

namespace {

// A connected pair of local sockets: what a server and a client are to each
// other, without ports.
struct SocketPair {
    int fds[2] = {-1, -1};
    SocketPair() { EXPECT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0); }
    ~SocketPair() {
        close_fd(fds[0]);
        close_fd(fds[1]);
    }
};

}  // namespace

// A client that hangs up must cost the server one failed send, not its life:
// the default SIGPIPE disposition would end the whole process.
TEST_F(NetworkIntrinsicsTest, SendingToAPeerThatWentAwayFailsInsteadOfKillingTheProcess) {
    std::signal(SIGPIPE, SIG_DFL);
    SocketPair pair;
    close_fd(pair.fds[1]);
    pair.fds[1] = -1;

    int64_t handle = as_int(MemoryManager::alloc_bytes(8));
    ASSERT_GE(handle, 0);
    EXPECT_EQ(as_int(call("syscall.send_buffer", {iv(pair.fds[0]), iv(handle), iv(0), iv(8)})), -1);
    MemoryManager::free_bytes(handle);
}

TEST_F(NetworkIntrinsicsTest, AHandlerInstalledByTheEmbedderIsLeftAlone) {
    struct sigaction mine {};
    mine.sa_handler = [](int) {};
    ::sigaction(SIGPIPE, &mine, nullptr);

    call("syscall.socket", {iv(AF_INET), iv(SOCK_STREAM), iv(0)});

    struct sigaction now {};
    ::sigaction(SIGPIPE, nullptr, &now);
    EXPECT_NE(now.sa_handler, SIG_IGN);
    EXPECT_NE(now.sa_handler, SIG_DFL);
    std::signal(SIGPIPE, SIG_IGN);
}

TEST_F(NetworkIntrinsicsTest, ReceiveTimeoutEndsAReadThatWouldBlockForever) {
    SocketPair pair;
    ASSERT_EQ(as_int(call("syscall.set_socket_timeout", {iv(pair.fds[0]), iv(80), iv(0)})), 0);

    int64_t handle = as_int(MemoryManager::alloc_bytes(8));
    ASSERT_GE(handle, 0);
    auto started = std::chrono::steady_clock::now();
    EXPECT_EQ(as_int(call("syscall.recv_buffer", {iv(pair.fds[0]), iv(handle), iv(0), iv(8)})), -1);
    auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
    MemoryManager::free_bytes(handle);

    EXPECT_GE(waited.count(), 60);
    EXPECT_LT(waited.count(), 3000);
}

TEST_F(NetworkIntrinsicsTest, TimeoutZeroMeansWaitAsLongAsItTakes) {
    SocketPair pair;
    ASSERT_EQ(as_int(call("syscall.set_socket_timeout", {iv(pair.fds[0]), iv(40), iv(40)})), 0);
    ASSERT_EQ(as_int(call("syscall.set_socket_timeout", {iv(pair.fds[0]), iv(0), iv(0)})), 0);

    // Data that is already there is read, and nothing times out.
    ASSERT_EQ(::send(pair.fds[1], "x", 1, 0), 1);
    int64_t handle = as_int(MemoryManager::alloc_bytes(8));
    ASSERT_GE(handle, 0);
    EXPECT_EQ(as_int(call("syscall.recv_buffer", {iv(pair.fds[0]), iv(handle), iv(0), iv(8)})), 1);
    MemoryManager::free_bytes(handle);
}

TEST_F(NetworkIntrinsicsTest, SendTimeoutEndsAWriteToAPeerThatNeverReads) {
    SocketPair pair;
    int small = 4096;
    ::setsockopt(pair.fds[0], SOL_SOCKET, SO_SNDBUF, &small, sizeof(small));
    ASSERT_EQ(as_int(call("syscall.set_socket_timeout", {iv(pair.fds[0]), iv(0), iv(80)})), 0);

    const int64_t size = 8 * 1024 * 1024;
    int64_t handle = as_int(MemoryManager::alloc_bytes(size));
    ASSERT_GE(handle, 0);
    auto started = std::chrono::steady_clock::now();
    EXPECT_EQ(as_int(call("syscall.send_buffer", {iv(pair.fds[0]), iv(handle), iv(0), iv(size)})), -1);
    auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
    MemoryManager::free_bytes(handle);

    EXPECT_LT(waited.count(), 3000);
}

TEST_F(NetworkIntrinsicsTest, TimeoutArgumentsAreValidated) {
    SocketPair pair;
    EXPECT_THROW(call("syscall.set_socket_timeout", {iv(pair.fds[0]), iv(-1), iv(0)}), DryadException);
    EXPECT_THROW(call("syscall.set_socket_timeout", {iv(pair.fds[0]), iv(0), iv(-1)}), DryadException);
    EXPECT_THROW(call("syscall.set_socket_timeout", {iv(pair.fds[0]), Value(std::string("1")), iv(0)}), DryadException);
    EXPECT_THROW(call("syscall.set_socket_timeout", {iv(pair.fds[0])}), DryadException);
    // A descriptor that is not open is an error result, like setsockopt.
    EXPECT_EQ(as_int(call("syscall.set_socket_timeout", {iv(99999), iv(10), iv(10)})), -1);
}

TEST_F(NetworkIntrinsicsTest, TimeoutNeedsNetworkAccess) {
    IntrinsicsRegistry::instance().set_network_allowed(false);
    EXPECT_THROW(call("syscall.set_socket_timeout", {iv(0), iv(10), iv(10)}), DryadException);
    IntrinsicsRegistry::instance().set_network_allowed(true);
}
