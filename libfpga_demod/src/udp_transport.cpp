#include "fpga_demod/udp_transport.hpp"

#include "fpga_demod/exceptions.hpp"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <limits>
#include <stdexcept>
#include <system_error>

namespace FpgaDemod {

#ifdef _WIN32
using SocketHandle = SOCKET;
constexpr SocketHandle cInvalidSocket = INVALID_SOCKET;
#else
using SocketHandle = int;
constexpr SocketHandle cInvalidSocket = -1;
#endif

class UdpPacketSocket::Implementation {
public:
  explicit Implementation(const UdpSocketOptions& options) : mOptions(options) {
    if (mOptions.receiveTimeout.count() < 0) {
      throw std::invalid_argument("UDP receive timeout cannot be negative");
    }

    initializeSocketPlatform();

    try {
      openSocket();
      configureSocketBuffer(SO_RCVBUF, mOptions.receiveBufferBytes, "SO_RCVBUF");
      configureSocketBuffer(SO_SNDBUF, mOptions.sendBufferBytes, "SO_SNDBUF");
      configureTimeout();
    } catch (...) {
      closeSocket(mSocket);
      shutdownSocketPlatform();
      throw;
    }
  }

  ~Implementation() {
    closeSocket(mSocket);
    shutdownSocketPlatform();
  }

  void sendPacket(const uint8_t* data, size_t size) {
    if (!mRemoteAddress.has_value()) {
      throw std::logic_error("UDP remote endpoint is not configured");
    }

    if (data == nullptr && size != 0) {
      throw std::invalid_argument("UDP packet data is null");
    }

    if (size > mOptions.maximumPacketBytes) {
      throw PacketTooLarge("UDP packet exceeds the configured maximum size");
    }

    const sockaddr_in& remoteAddress = *mRemoteAddress;

#ifdef _WIN32
    if (size > static_cast<size_t>(std::numeric_limits<int>::max())) {
      throw PacketTooLarge("UDP packet exceeds the Winsock size limit");
    }

    const int sentBytes = sendto(mSocket, reinterpret_cast<const char*>(data), static_cast<int>(size), 0, reinterpret_cast<const sockaddr*>(&remoteAddress), sizeof(remoteAddress));
    if (sentBytes == SOCKET_ERROR) {
      throwSocketError("sendto");
    }
#else
    const ssize_t sentBytes = sendto(mSocket, data, size, 0, reinterpret_cast<const sockaddr*>(&remoteAddress), sizeof(remoteAddress));
    if (sentBytes == -1) {
      throwSocketError("sendto");
    }
#endif

    if (static_cast<size_t>(sentBytes) != size) {
      throw TransportException("sendto sent an incomplete UDP packet");
    }
  }

  std::optional<size_t> receivePacket(uint8_t* data, size_t capacity) {
    if (data == nullptr && capacity != 0) {
      throw std::invalid_argument("UDP receive buffer is null");
    }

    const size_t receiveCapacity = std::min(capacity, mOptions.maximumPacketBytes);

#ifdef _WIN32
    if (receiveCapacity > static_cast<size_t>(std::numeric_limits<int>::max())) {
      throw PacketTooLarge("UDP receive buffer exceeds the Winsock size limit");
    }

    const int receivedBytes = recvfrom(mSocket, reinterpret_cast<char*>(data), static_cast<int>(receiveCapacity), 0, nullptr, nullptr);
    if (receivedBytes == SOCKET_ERROR) {
      const int error = lastSocketError();
      if (error == WSAETIMEDOUT || error == WSAEWOULDBLOCK) {
        return std::nullopt;
      }
      if (error == WSAEMSGSIZE) {
        throw PacketTooLarge("Received UDP packet exceeds the receive buffer");
      }
      throw std::system_error(error, std::system_category(), "recvfrom");
    }

    return static_cast<size_t>(receivedBytes);
#else
    iovec buffer;
    buffer.iov_base = data;
    buffer.iov_len = receiveCapacity;

    msghdr message{};
    message.msg_iov = &buffer;
    message.msg_iovlen = 1;

    const ssize_t receivedBytes = recvmsg(mSocket, &message, 0);
    if (receivedBytes == -1) {
      const int error = lastSocketError();
      if (error == EAGAIN || error == EWOULDBLOCK) {
        return std::nullopt;
      }
      throw std::system_error(error, std::system_category(), "recvmsg");
    }

    if ((message.msg_flags & MSG_TRUNC) != 0) {
      throw PacketTooLarge("Received UDP packet exceeds the receive buffer");
    }

    return static_cast<size_t>(receivedBytes);
#endif
  }

  size_t maximumPacketBytes() const noexcept {
    return mOptions.maximumPacketBytes;
  }

private:
  static void initializeSocketPlatform() {
#ifdef _WIN32
    WSADATA wsaData;
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
      throw TransportException("Could not initialize Winsock");
    }
#endif
  }

  static void shutdownSocketPlatform() noexcept {
#ifdef _WIN32
    WSACleanup();
#endif
  }

  static void closeSocket(SocketHandle socket) noexcept {
    if (socket == cInvalidSocket) {
      return;
    }

#ifdef _WIN32
    closesocket(socket);
#else
    close(socket);
#endif
  }

  static int lastSocketError() noexcept {
#ifdef _WIN32
    return WSAGetLastError();
#else
    return errno;
#endif
  }

  [[noreturn]] static void throwSocketError(const char* operation) {
    throw std::system_error(lastSocketError(), std::system_category(), operation);
  }

  static sockaddr_in makeAddress(const UdpEndpoint& endpoint, const char* description) {
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(endpoint.port);

    const int result = inet_pton(AF_INET, endpoint.host.c_str(), &address.sin_addr);
    if (result == 0) {
      throw std::invalid_argument(std::string("UDP ") + description + " host is not a valid IPv4 address");
    }
    if (result == -1) {
      throwSocketError("inet_pton");
    }

    return address;
  }

  void openSocket() {
    mSocket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (mSocket == cInvalidSocket) {
      throwSocketError("socket");
    }

    const sockaddr_in localAddress = makeAddress(mOptions.localEndpoint, "local");
    if (bind(mSocket, reinterpret_cast<const sockaddr*>(&localAddress), sizeof(localAddress)) != 0) {
      throwSocketError("bind");
    }

    if (mOptions.remoteEndpoint.has_value()) {
      mRemoteAddress = makeAddress(*mOptions.remoteEndpoint, "remote");
    }
  }

  void configureTimeout() {
#ifdef _WIN32
    if (mOptions.receiveTimeout.count() > static_cast<int64_t>(std::numeric_limits<DWORD>::max())) {
      throw std::invalid_argument("UDP receive timeout exceeds the Winsock limit");
    }

    const DWORD timeoutMilliseconds = static_cast<DWORD>(mOptions.receiveTimeout.count());
    if (setsockopt(mSocket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMilliseconds), sizeof(timeoutMilliseconds)) != 0) {
      throwSocketError("setsockopt");
    }
#else
    const auto timeoutSeconds = std::chrono::duration_cast<std::chrono::seconds>(mOptions.receiveTimeout);
    const auto timeoutMicroseconds = std::chrono::duration_cast<std::chrono::microseconds>(mOptions.receiveTimeout - timeoutSeconds);

    timeval timeout{};
    timeout.tv_sec = timeoutSeconds.count();
    timeout.tv_usec = timeoutMicroseconds.count();

    if (setsockopt(mSocket, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) != 0) {
      throwSocketError("setsockopt");
    }
#endif
  }

  void configureSocketBuffer(int option, const std::optional<size_t>& requestedBytes, const char* optionName) {
    if (!requestedBytes.has_value()) {
      return;
    }
    if (*requestedBytes == 0) {
      throw std::invalid_argument(std::string("UDP ") + optionName + " size cannot be zero");
    }
    if (*requestedBytes > static_cast<size_t>(std::numeric_limits<int>::max())) {
      throw std::invalid_argument(std::string("UDP ") + optionName + " size exceeds the socket API limit");
    }

    const int bufferBytes = static_cast<int>(*requestedBytes);
#ifdef _WIN32
    const int result = setsockopt(mSocket, SOL_SOCKET, option, reinterpret_cast<const char*>(&bufferBytes), sizeof(bufferBytes));
#else
    const int result = setsockopt(mSocket, SOL_SOCKET, option, &bufferBytes, sizeof(bufferBytes));
#endif
    if (result != 0) {
      throwSocketError(optionName);
    }
  }

  UdpSocketOptions mOptions;
  SocketHandle mSocket = cInvalidSocket;
  std::optional<sockaddr_in> mRemoteAddress;
};

UdpPacketSocket::UdpPacketSocket(const UdpSocketOptions& options) : mImplementation(std::make_unique<Implementation>(options)) {}

UdpPacketSocket::~UdpPacketSocket() = default;

void UdpPacketSocket::sendPacket(const uint8_t* data, size_t size) {
  mImplementation->sendPacket(data, size);
}

std::optional<size_t> UdpPacketSocket::receivePacket(uint8_t* data, size_t capacity) {
  return mImplementation->receivePacket(data, capacity);
}

size_t UdpPacketSocket::maximumPacketBytes() const noexcept {
  return mImplementation->maximumPacketBytes();
}

} // namespace FpgaDemod
