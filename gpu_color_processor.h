#pragma once
#include "white_balance_stabilization_core.h"
#include "frame_payload_core.h"
#include <memory>
#include <string>
namespace jcut::vulkan {
// Owns a private Vulkan queue for background analysis/export. Analysis reads
// only region statistics back; decoded image pixels stay in device memory.
class GpuColorProcessor {
public:
    GpuColorProcessor();
    ~GpuColorProcessor();
    // Normalized source bounds (left, top, right, bottom). A neutral reference
    // region can exclude colored screens/subjects without downloading pixels.
    bool probe(const core::FramePayloadCore& frame, white_balance::Probe* result, std::string* error,
               const std::array<float,4>& bounds = {0,0,1,1});
    bool probe(const core::ImageBuffer& image, white_balance::Probe* result, std::string* error,
               const std::array<float,4>& bounds = {0,0,1,1});
    bool correct(const core::FramePayloadCore& frame, const std::array<double,3>& gain,
                 core::SizeI outputSize, core::ImageBuffer* image, std::string* error);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
