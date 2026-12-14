#pragma once

#include <chrono>
#include <memory>
#include <mutex>

#include "fpga_demod/config_access.hpp"
#include "fpga_demod/packet_transport.hpp"

namespace FpgaDemod {

class PacketizedConfigAccess final : public ConfigAccess {
public:
  // Share this object between callers using the same config connection.
  explicit PacketizedConfigAccess(std::shared_ptr<PacketSender> sender, std::shared_ptr<PacketReceiver> receiver, std::chrono::milliseconds replyTimeout = std::chrono::milliseconds{100});

  void write(const ConfigWrite& config) override;
  void writeVerified(const ConfigWrite& write) override;
  uint32_t read(uint16_t address) override;

private:
  void writeUnlocked(const ConfigWrite& config);
  uint32_t readUnlocked(uint16_t address);
  static uint32_t verificationMask(const ConfigWrite& config);

  std::shared_ptr<PacketSender> mSender;
  std::shared_ptr<PacketReceiver> mReceiver;
  std::chrono::milliseconds mReplyTimeout;
  std::mutex mMutex;
  uint32_t mNextRequestId{0};
};

} // namespace FpgaDemod
