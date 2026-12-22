#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
// Small cross-platform socket helpers (Winsock on Windows, BSD sockets elsewhere).
#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <winsock2.h>
  #include <ws2tcpip.h>
  using sock_t = SOCKET;
  constexpr sock_t BAD_SOCK = INVALID_SOCKET;
  inline void net_init() { WSADATA d; WSAStartup(MAKEWORD(2, 2), &d); }
  inline void net_close(sock_t s) { closesocket(s); }
  inline bool would_block() { return WSAGetLastError() == WSAEWOULDBLOCK; }
  inline void set_nonblocking(sock_t s) { u_long on = 1; ioctlsocket(s, FIONBIO, &on); }
#else
  #include <arpa/inet.h>
  #include <errno.h>
  #include <fcntl.h>
  #include <netinet/in.h>
  #include <netinet/tcp.h>
  #include <sys/socket.h>
  #include <unistd.h>
  using sock_t = int;
  constexpr sock_t BAD_SOCK = -1;
  inline void net_init() {}
  inline void net_close(sock_t s) { close(s); }
  inline bool would_block() { return errno == EWOULDBLOCK || errno == EAGAIN; }
  inline void set_nonblocking(sock_t s) { fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK); }
#endif
#ifndef MSG_NOSIGNAL
  #define MSG_NOSIGNAL 0
#endif

inline sockaddr_in loopback_addr(uint16_t port) {
    sockaddr_in a;
    std::memset(&a, 0, sizeof(a));
    a.sin_family      = AF_INET;
    a.sin_port        = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   // 127.0.0.1: this machine only
    return a;
}

// UDP socket bound to a local port, non-blocking, with a big receive buffer.
inline sock_t udp_receiver(uint16_t port) {
    sock_t s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == BAD_SOCK) return BAD_SOCK;
    int rcvbuf = 4 * 1024 * 1024;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&rcvbuf), sizeof(rcvbuf));
    sockaddr_in a = loopback_addr(port);
    if (bind(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) { net_close(s); return BAD_SOCK; }
    set_nonblocking(s);
    return s;
}

inline sock_t udp_sender() { return socket(AF_INET, SOCK_DGRAM, 0); }

inline void set_nodelay(sock_t s) {
    int one = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof(one));
}

inline sock_t tcp_listener(uint16_t port) {
    sock_t s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == BAD_SOCK) return BAD_SOCK;
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&one), sizeof(one));
    sockaddr_in a = loopback_addr(port);
    if (bind(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) { net_close(s); return BAD_SOCK; }
    if (listen(s, 1) != 0) { net_close(s); return BAD_SOCK; }
    return s;
}

inline sock_t tcp_accept(sock_t listener) {
    sock_t c = accept(listener, nullptr, nullptr);
    if (c != BAD_SOCK) set_nodelay(c);
    return c;
}

inline sock_t tcp_connect(uint16_t port) {
    sock_t s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == BAD_SOCK) return BAD_SOCK;
    sockaddr_in a = loopback_addr(port);
    if (connect(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) { net_close(s); return BAD_SOCK; }
    set_nodelay(s);
    return s;
}

// Send all n bytes (spins if the socket buffer is momentarily full).
inline bool tcp_send_all(sock_t s, const void* data, size_t n) {
    const char* p = static_cast<const char*>(data);
    while (n > 0) {
        const int sent = static_cast<int>(send(s, p, static_cast<int>(n), MSG_NOSIGNAL));
        if (sent > 0) { p += sent; n -= static_cast<size_t>(sent); }
        else if (!would_block()) return false;
    }
    return true;
}