#include "fpga_demod_block.h"

#include <volk/volk.h>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace SatDumpFpgaDemod {

static_assert(std::is_standard_layout_v<complex_t>);
static_assert(sizeof(complex_t) == 2 * sizeof(float));
static_assert(offsetof(complex_t, real) == 0);
static_assert(offsetof(complex_t, imag) == sizeof(float));
static_assert(std::is_trivially_copyable_v<FpgaDemod::IqSample>);
static_assert(sizeof(FpgaDemod::IqSample) == 2 * sizeof(int8_t));

FpgaDemodBlock::FpgaDemodBlock(std::shared_ptr<dsp::stream<complex_t>> input, std::unique_ptr<FpgaDemod::IqSink> sink, std::unique_ptr<FpgaDemod::IqSource> source)
  : outputStream(std::make_shared<dsp::stream<complex_t>>())
  , mInputStream(std::move(input))
  , mSink(std::move(sink))
  , mSource(std::move(source)) {
  if (mInputStream == nullptr) {
    throw std::invalid_argument("FPGA demodulator input stream is null");
  }
  if (mSink == nullptr) {
    throw std::invalid_argument("FPGA demodulator IQ sink is null");
  }
  if (mSource == nullptr) {
    throw std::invalid_argument("FPGA demodulator IQ source is null");
  }

  mInputSampleBuffer.resize(dsp::STREAM_BUFFER_SIZE);
  mOutputSampleBuffer.resize(dsp::STREAM_BUFFER_SIZE);
}

FpgaDemodBlock::~FpgaDemodBlock() {
  try {
    stop();
  } catch (...) {
  }
}

void FpgaDemodBlock::start() {
  std::lock_guard lifecycleLock(mLifecycleMutex);

  if (mRunning || mReceiveThread.joinable() || mTransmitThread.joinable() || mPublishThread.joinable()) {
    throw std::logic_error("FPGA demodulator block is already running");
  }

  {
    std::lock_guard lock(mWorkerExceptionMutex);
    mWorkerException = nullptr;
  }

  mInputStream->clearReadStop();
  outputStream->clearReadStop();
  outputStream->clearWriteStop();
  mNextInputSampleIndex = 0;
  mTransmitFinished = false;
  mSequenceDiscontinuityCount = 0;
  mMissingSampleCount = 0;
  mOutputQueue.clear();
  mQueuedSampleCount = 0;

  {
    std::lock_guard lock(mSampleRateMutex);
    mSampleRateMeasurementStart = std::chrono::steady_clock::now();
    mTransmittedSampleCount = 0;
    mReceivedSampleCount = 0;
    mPreviousTransmittedSampleCount = 0;
    mPreviousReceivedSampleCount = 0;
    mTransmitRateMsps = 0.0;
    mReceiveRateMsps = 0.0;
  }

  mRunning = true;

  try {
    mReceiveThread = std::thread(&FpgaDemodBlock::receive, this);
    mTransmitThread = std::thread(&FpgaDemodBlock::transmit, this);
    mPublishThread = std::thread(&FpgaDemodBlock::publish, this);
  } catch (...) {
    requestStop();
    if (mReceiveThread.joinable()) {
      mReceiveThread.join();
    }
    if (mTransmitThread.joinable()) {
      mTransmitThread.join();
    }
    if (mPublishThread.joinable()) {
      mPublishThread.join();
    }
    throw;
  }
}

void FpgaDemodBlock::stop() {
  std::lock_guard lifecycleLock(mLifecycleMutex);

  requestStop();

  if (mTransmitThread.joinable()) {
    mTransmitThread.join();
  }
  if (mReceiveThread.joinable()) {
    mReceiveThread.join();
  }
  if (mPublishThread.joinable()) {
    mPublishThread.join();
  }

  rethrowWorkerException();
}

float FpgaDemodBlock::inputGain() const noexcept {
  return mInputGain.load(std::memory_order_relaxed);
}

void FpgaDemodBlock::setInputGain(float gain) noexcept {
  mInputGain.store(gain, std::memory_order_relaxed);
}

void FpgaDemodBlock::transmit() {
  try {
    while (mRunning) {
      const int sampleCount = mInputStream->read();

      if (sampleCount <= 0) {
        mInputStream->flush();
        break;
      }

      const float scale = cIqScale * inputGain();
      volk_32f_s32f_convert_8i(reinterpret_cast<int8_t*>(mInputSampleBuffer.data()), reinterpret_cast<const float*>(mInputStream->readBuf), scale, static_cast<unsigned int>(sampleCount * 2));

      mInputStream->flush();

      {
        std::unique_lock lock(mOutputQueueMutex);

        mTransmitAllowed.wait(lock, [this] {
          return !mRunning || mQueuedSampleCount < cMaximumQueuedSamples;
        });
      }

      if (!mRunning) {
        break;
      }

      mSink->write(mInputSampleBuffer.data(), static_cast<size_t>(sampleCount), mNextInputSampleIndex);
      mNextInputSampleIndex += static_cast<uint64_t>(sampleCount);
      mTransmittedSampleCount.fetch_add(static_cast<uint64_t>(sampleCount), std::memory_order_relaxed);
    }

    mSink->flush();
    mTransmitFinished = true;
  } catch (...) {
    storeWorkerException();
    requestStop();
  }
}

void FpgaDemodBlock::receive() {
  try {
    std::optional<uint64_t> expectedSampleIndex;

    while (mRunning) {
      const auto result = mSource->read(mOutputSampleBuffer.data(), mOutputSampleBuffer.size());

      if (!result) {
        if (mTransmitFinished) {
          break;
        }
        continue;
      }

      mReceivedSampleCount.fetch_add(static_cast<uint64_t>(result->sampleCount), std::memory_order_relaxed);

      if (result->sequenceDiscontinuity.has_value()) {
        ++mSequenceDiscontinuityCount;
      }

      const uint64_t nextSampleIndex = result->firstSampleIndex + static_cast<uint64_t>(result->sampleCount);
      if (!expectedSampleIndex.has_value()) {
        expectedSampleIndex = nextSampleIndex;
      } else {
        if (result->firstSampleIndex > *expectedSampleIndex) {
          mMissingSampleCount += result->firstSampleIndex - *expectedSampleIndex;
        }
        *expectedSampleIndex = std::max(*expectedSampleIndex, nextSampleIndex);
      }

      {
        std::unique_lock lock(mOutputQueueMutex);
        OutputChunk chunk;
        chunk.samples.assign(mOutputSampleBuffer.begin(), mOutputSampleBuffer.begin() + result->sampleCount);
        mQueuedSampleCount += result->sampleCount;
        mOutputQueue.emplace_back(std::move(chunk));
      }
      mOutputAvailable.notify_all();
    }
  } catch (...) {
    storeWorkerException();
    requestStop();
  }
}

void FpgaDemodBlock::publish() {
  try {
    while (mRunning) {
      OutputChunk chunk;
      {
        std::unique_lock lock(mOutputQueueMutex);

        mOutputAvailable.wait(lock, [this]() {
          return !mOutputQueue.empty() || !mRunning;
        });

        if (!mRunning && mOutputQueue.empty()) {
          break;
        }

        chunk = std::move(mOutputQueue.front());
        mOutputQueue.pop_front();
      }

      volk_8i_s32f_convert_32f(reinterpret_cast<float*>(outputStream->writeBuf), reinterpret_cast<const int8_t*>(chunk.samples.data()), 128, static_cast<unsigned int>(chunk.samples.size() * 2));

      if (!outputStream->swap(static_cast<int>(chunk.samples.size()))) {
        break;
      }

      {
        std::lock_guard lock(mOutputQueueMutex);
        mQueuedSampleCount -= chunk.samples.size();
      }
      mTransmitAllowed.notify_one();
    }

    outputStream->stopReader();

  } catch (...) {
    storeWorkerException();
    requestStop();
  }
}

double FpgaDemodBlock::transmitRateMsps() {
  std::lock_guard lock(mSampleRateMutex);
  updateSampleRates();
  return mTransmitRateMsps;
}

double FpgaDemodBlock::receiveRateMsps() {
  std::lock_guard lock(mSampleRateMutex);
  updateSampleRates();
  return mReceiveRateMsps;
}

void FpgaDemodBlock::updateSampleRates() {
  const auto now = std::chrono::steady_clock::now();
  const auto elapsed = now - mSampleRateMeasurementStart;
  if (elapsed < cSampleRateUpdateInterval) {
    return;
  }

  const uint64_t transmittedSampleCount = mTransmittedSampleCount.load(std::memory_order_relaxed);
  const uint64_t receivedSampleCount = mReceivedSampleCount.load(std::memory_order_relaxed);
  const double elapsedSeconds = std::chrono::duration<double>(elapsed).count();

  mTransmitRateMsps = static_cast<double>(transmittedSampleCount - mPreviousTransmittedSampleCount) / elapsedSeconds / cSamplesPerMegaSample;
  mReceiveRateMsps = static_cast<double>(receivedSampleCount - mPreviousReceivedSampleCount) / elapsedSeconds / cSamplesPerMegaSample;
  mPreviousTransmittedSampleCount = transmittedSampleCount;
  mPreviousReceivedSampleCount = receivedSampleCount;
  mSampleRateMeasurementStart = now;
}

uint64_t FpgaDemodBlock::sequenceDiscontinuityCount() const noexcept {
  return mSequenceDiscontinuityCount.load();
}

uint64_t FpgaDemodBlock::missingSampleCount() const noexcept {
  return mMissingSampleCount.load();
}

void FpgaDemodBlock::requestStop() {
  mRunning = false;
  mOutputAvailable.notify_all();
  mTransmitAllowed.notify_all();
  mInputStream->stopReader();
  outputStream->stopReader();
  outputStream->stopWriter();
}

void FpgaDemodBlock::storeWorkerException() {
  std::lock_guard lock(mWorkerExceptionMutex);
  if (mWorkerException == nullptr) {
    mWorkerException = std::current_exception();
  }
}

void FpgaDemodBlock::rethrowWorkerException() {
  std::exception_ptr exception;
  {
    std::lock_guard lock(mWorkerExceptionMutex);
    exception = mWorkerException;
    mWorkerException = nullptr;
  }

  if (exception != nullptr) {
    std::rethrow_exception(exception);
  }
}

} // namespace SatDumpFpgaDemod
