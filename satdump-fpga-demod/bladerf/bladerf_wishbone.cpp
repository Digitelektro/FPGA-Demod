#include <algorithm>
#include <sstream>
#include <stdexcept>

#include "bladerf_session.h"

namespace SatDumpFpgaDemod {

void BladeRfSession::writeRegister(const FpgaDemod::ConfigWrite& write) {
  using FpgaDemod::RegisterAddress;
  const auto address = static_cast<RegisterAddress>(write.address);
  const auto writeStatus = bladerf_wishbone_master_write(get(), write.address, write.value);
  uint32_t actual = 0;
  int readStatus = 0;
  const bool verify = address != RegisterAddress::cClearIntegrators && address != RegisterAddress::cTimingLoadPhase;
  if (writeStatus == 0 && verify) {
    readStatus = bladerf_wishbone_master_read(get(), write.address, &actual);
  }
  if (writeStatus != 0 || readStatus != 0 || (verify && actual != write.value)) {
    std::ostringstream error;
    error << "bladeRF Wishbone register 0x" << std::hex << write.address;
    if (writeStatus != 0) {
      error << " write failed: " << bladerf_strerror(writeStatus);
    } else if (readStatus != 0) {
      error << " read failed: " << bladerf_strerror(readStatus);
    } else {
      error << " readback mismatch (expected 0x" << write.value << ", got 0x" << actual << ')';
    }
    throw std::runtime_error(error.str());
  }
}

BladeRfSymbolQueue::Subscription BladeRfSession::configureAndAttach(const std::vector<FpgaDemod::ConfigWrite>& writes) {
  const std::lock_guard lock(mControlMutex);
  if (mSymbolQueue->activeSubscription()) {
    throw std::runtime_error("A pipeline is already using this bladeRF FPGA source");
  }
  if (std::any_of(writes.begin(), writes.end(), [](const auto& write) {
        return write.byteStrobe == 0;
      })) {
    throw std::invalid_argument("Invalid bladeRF FPGA configuration word");
  }
  for (const auto& write : writes) {
    if (!mStreaming) {
      throw std::runtime_error("bladeRF FPGA source stopped during configuration");
    }
    writeRegister(write);
  }
  const auto subscription = mSymbolQueue->attach();
  if (!subscription) {
    throw std::runtime_error("Could not attach to bladeRF recovered symbols");
  }
  return *subscription;
}

void BladeRfSession::clearIntegrators(BladeRfSymbolQueue::Subscription subscription, FpgaDemod::IntegratorClearMask mask) {
  const std::lock_guard lock(mControlMutex);
  if (mStreaming && mSymbolQueue->activeSubscription() == subscription) {
    writeRegister(FpgaDemod::makeClearIntegrators(mask));
  }
}

} // namespace SatDumpFpgaDemod
