#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "fpga_demod/packetized_iq_sink.hpp"
#include "fpga_demod/protocol.hpp"
#include "fpga_demod/udp_transport.hpp"

namespace FpgaDemodBenchmark {

constexpr const char* cDefaultDestinationAddress = "192.168.3.2";
constexpr uint16_t cDefaultDestinationPort = 8000;
constexpr double cDefaultDurationSeconds = 5.0;
constexpr std::chrono::milliseconds cWarmupDuration{500};
constexpr size_t cSamplesPerWrite = 131'072;
constexpr size_t cMaximumIpv4UdpPayloadBytes = 65'507;
constexpr size_t cEthernetOverheadBytes = 66;
constexpr double cBitsPerByte = 8.0;
constexpr double cUnitsPerMega = 1'000'000.0;

struct TrafficTotals {
  uint64_t packetCount;
  uint64_t udpPayloadBytes;
  uint64_t wireBytes;
};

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

TrafficTotals calculateTrafficTotals(uint64_t sampleCount, size_t maximumPacketBytes) {
  const uint64_t samplesPerPacket = FpgaDemod::maximumIqSamplesForPacket(maximumPacketBytes);
  const uint64_t fullPacketCount = sampleCount / samplesPerPacket;
  const uint64_t remainingSamples = sampleCount % samplesPerPacket;
  const uint64_t partialPacketCount = remainingSamples == 0 ? 0 : 1;
  const uint64_t packetCount = fullPacketCount + partialPacketCount;
  const uint64_t partialPacketBytes = remainingSamples == 0 ? 0 : FpgaDemod::iqPacketBytesForSamples(static_cast<size_t>(remainingSamples));
  const uint64_t udpPayloadBytes = fullPacketCount * maximumPacketBytes + partialPacketBytes;
  return {
    packetCount,
    udpPayloadBytes,
    udpPayloadBytes + packetCount * cEthernetOverheadBytes,
  };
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
  if (packetBytes > cMaximumIpv4UdpPayloadBytes || !FpgaDemod::isValidIqPacketBytes(static_cast<size_t>(packetBytes)) || FpgaDemod::maximumIqSamplesForPacket(static_cast<size_t>(packetBytes)) == 0) {
    throw std::invalid_argument("Packet size must hold an IQPK header and a whole number of IQ samples, without exceeding 65507 bytes");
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

  auto socket = std::make_shared<FpgaDemod::UdpPacketSocket>(options);
  FpgaDemod::PacketizedIqSink sink(socket);

  std::vector<FpgaDemod::IqSample> samples(cSamplesPerWrite);
  std::mt19937 randomGenerator(std::random_device{}());
  std::uniform_int_distribution<int> sampleDistribution(std::numeric_limits<int8_t>::min(), std::numeric_limits<int8_t>::max());
  for (FpgaDemod::IqSample& sample : samples) {
    sample = {
      static_cast<int8_t>(sampleDistribution(randomGenerator)),
      static_cast<int8_t>(sampleDistribution(randomGenerator)),
    };
  }

  uint64_t firstSampleIndex = 0;
  const auto warmupEnd = std::chrono::steady_clock::now() + cWarmupDuration;
  while (std::chrono::steady_clock::now() < warmupEnd) {
    sink.write(samples.data(), samples.size(), firstSampleIndex);
    firstSampleIndex += samples.size();
  }
  sink.flush();

  const auto measurementStart = std::chrono::steady_clock::now();
  const auto measurementEnd = measurementStart + std::chrono::duration<double>(durationSeconds);
  uint64_t transmittedSampleCount = 0;
  while (std::chrono::steady_clock::now() < measurementEnd) {
    sink.write(samples.data(), samples.size(), firstSampleIndex);
    firstSampleIndex += samples.size();
    transmittedSampleCount += samples.size();
  }
  sink.flush();
  const auto actualEnd = std::chrono::steady_clock::now();

  const double elapsedSeconds = std::chrono::duration<double>(actualEnd - measurementStart).count();
  const TrafficTotals traffic = calculateTrafficTotals(transmittedSampleCount, static_cast<size_t>(packetBytes));
  const double packetsPerSecond = static_cast<double>(traffic.packetCount) / elapsedSeconds;
  const double payloadMegabitsPerSecond = static_cast<double>(traffic.udpPayloadBytes) * cBitsPerByte / elapsedSeconds / cUnitsPerMega;
  const double wireMegabitsPerSecond = static_cast<double>(traffic.wireBytes) * cBitsPerByte / elapsedSeconds / cUnitsPerMega;
  const double iqMsps = static_cast<double>(transmittedSampleCount) / elapsedSeconds / cUnitsPerMega;

  std::cout << std::fixed << std::setprecision(2);
  std::cout << "Destination:        " << destinationAddress << ':' << destinationPort << '\n';
  std::cout << "Maximum IQPK size:  " << packetBytes << " bytes\n";
  std::cout << "Elapsed:            " << elapsedSeconds << " s\n";
  std::cout << "IQ samples sent:    " << transmittedSampleCount << '\n';
  std::cout << "Packets sent:       " << traffic.packetCount << '\n';
  std::cout << "Packet rate:        " << packetsPerSecond << " packets/s\n";
  std::cout << "UDP payload rate:   " << payloadMegabitsPerSecond << " Mbit/s\n";
  std::cout << "Estimated wire rate:" << ' ' << wireMegabitsPerSecond << " Mbit/s\n";
  std::cout << "IQ rate:            " << iqMsps << " Msps\n";

  return 0;
}

} // namespace FpgaDemodBenchmark

int main(int argc, char** argv) {
  try {
    return FpgaDemodBenchmark::run(argc, argv);
  } catch (const std::exception& exception) {
    std::cerr << "IQPK benchmark failed: " << exception.what() << '\n';
    FpgaDemodBenchmark::printUsage(argv[0]);
    return 1;
  }
}
