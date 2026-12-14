#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "fpga_demod/protocol.hpp"
#include "fpga_demod/udp_transport.hpp"

namespace FpgaDemodBenchmark {

constexpr const char* cDefaultDestinationAddress = "192.168.3.2";
constexpr uint16_t cDefaultDestinationPort = 8000;
constexpr double cDefaultDurationSeconds = 5.0;
constexpr std::chrono::milliseconds cWarmupDuration{500};
constexpr size_t cMaximumIpv4UdpPayloadBytes = 65'507;
constexpr size_t cEthernetOverheadBytes = 66;
constexpr double cBitsPerByte = 8.0;
constexpr double cUnitsPerMega = 1'000'000.0;

uint64_t parseUnsigned(const char* text, const char* description) {
  size_t parsedCharacters = 0;
  const unsigned long long value = std::stoull(text, &parsedCharacters, 10);
  if (text[parsedCharacters] != '\0') {
    throw std::invalid_argument(std::string("Invalid ") + description + ": " + text);
  }
  return static_cast<uint64_t>(value);
}

double parseDuration(const char* text) {
  size_t parsedCharacters = 0;
  const double duration = std::stod(text, &parsedCharacters);
  if (text[parsedCharacters] != '\0' || duration <= 0.0) {
    throw std::invalid_argument(std::string("Invalid duration: ") + text);
  }
  return duration;
}

void printUsage(const char* executable) {
  std::cerr << "Usage: " << executable << " [address] [port] [seconds] [packet-bytes] [send-buffer-bytes]\n"
            << "Defaults: " << cDefaultDestinationAddress << ' ' << cDefaultDestinationPort << ' ' << cDefaultDurationSeconds << ' ' << FpgaDemod::cDefaultUdpPacketBytes << " 0\n"
            << "A send-buffer value of 0 keeps the operating-system default.\n";
}

int run(int argc, char** argv) {
  if (argc > 6) {
    printUsage(argv[0]);
    return 2;
  }

  const std::string destinationAddress = argc > 1 ? argv[1] : cDefaultDestinationAddress;
  const uint64_t destinationPort = argc > 2 ? parseUnsigned(argv[2], "port") : cDefaultDestinationPort;
  const double durationSeconds = argc > 3 ? parseDuration(argv[3]) : cDefaultDurationSeconds;
  const uint64_t packetBytes = argc > 4 ? parseUnsigned(argv[4], "packet size") : FpgaDemod::cDefaultUdpPacketBytes;
  const uint64_t sendBufferBytes = argc > 5 ? parseUnsigned(argv[5], "send-buffer size") : 0;

  if (destinationPort == 0 || destinationPort > std::numeric_limits<uint16_t>::max()) {
    throw std::invalid_argument("UDP port must be between 1 and 65535");
  }
  if (packetBytes == 0 || packetBytes > cMaximumIpv4UdpPayloadBytes) {
    throw std::invalid_argument("UDP packet size must be between 1 and 65507 bytes");
  }
  if (sendBufferBytes > static_cast<uint64_t>(std::numeric_limits<int>::max())) {
    throw std::invalid_argument("Send-buffer size exceeds the socket API limit");
  }

  FpgaDemod::UdpSocketOptions options;
  options.remoteEndpoint = FpgaDemod::UdpEndpoint{destinationAddress, static_cast<uint16_t>(destinationPort)};
  options.maximumPacketBytes = static_cast<size_t>(packetBytes);
  if (sendBufferBytes != 0) {
    options.sendBufferBytes = static_cast<size_t>(sendBufferBytes);
  }

  FpgaDemod::UdpPacketSocket socket(options);

  std::vector<uint8_t> packet(static_cast<size_t>(packetBytes));
  std::mt19937 randomGenerator(std::random_device{}());
  std::uniform_int_distribution<unsigned int> byteDistribution(0, 255);
  for (uint8_t& byte : packet) {
    byte = static_cast<uint8_t>(byteDistribution(randomGenerator));
  }

  const auto warmupEnd = std::chrono::steady_clock::now() + cWarmupDuration;
  while (std::chrono::steady_clock::now() < warmupEnd) {
    socket.sendPacket(packet.data(), packet.size());
  }

  const auto measurementStart = std::chrono::steady_clock::now();
  const auto measurementEnd = measurementStart + std::chrono::duration<double>(durationSeconds);
  uint64_t packetCount = 0;
  while (std::chrono::steady_clock::now() < measurementEnd) {
    socket.sendPacket(packet.data(), packet.size());
    ++packetCount;
  }
  const auto actualEnd = std::chrono::steady_clock::now();

  const double elapsedSeconds = std::chrono::duration<double>(actualEnd - measurementStart).count();
  const double packetsPerSecond = static_cast<double>(packetCount) / elapsedSeconds;
  const double payloadMegabitsPerSecond = packetsPerSecond * static_cast<double>(packetBytes) * cBitsPerByte / cUnitsPerMega;
  const double wireMegabitsPerSecond = packetsPerSecond * static_cast<double>(packetBytes + cEthernetOverheadBytes) * cBitsPerByte / cUnitsPerMega;

  std::cout << std::fixed << std::setprecision(2);
  std::cout << "Destination:        " << destinationAddress << ':' << destinationPort << '\n';
  std::cout << "UDP payload:        " << packetBytes << " bytes\n";
  std::cout << "Elapsed:            " << elapsedSeconds << " s\n";
  std::cout << "Packets sent:       " << packetCount << '\n';
  std::cout << "Packet rate:        " << packetsPerSecond << " packets/s\n";
  std::cout << "UDP payload rate:   " << payloadMegabitsPerSecond << " Mbit/s\n";
  std::cout << "Estimated wire rate:" << ' ' << wireMegabitsPerSecond << " Mbit/s\n";

  if (packetBytes >= FpgaDemod::cIqPacketHeaderBytes) {
    const size_t samplesPerPacket = FpgaDemod::maximumIqSamplesForPacket(static_cast<size_t>(packetBytes));
    const double equivalentIqMsps = packetsPerSecond * static_cast<double>(samplesPerPacket) / cUnitsPerMega;
    std::cout << "Equivalent IQ rate: " << equivalentIqMsps << " Msps (with a 16-byte IQPK header)\n";
  }

  return 0;
}

} // namespace FpgaDemodBenchmark

int main(int argc, char** argv) {
  try {
    return FpgaDemodBenchmark::run(argc, argv);
  } catch (const std::exception& exception) {
    std::cerr << "UDP benchmark failed: " << exception.what() << '\n';
    FpgaDemodBenchmark::printUsage(argv[0]);
    return 1;
  }
}
