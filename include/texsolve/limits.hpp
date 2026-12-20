#ifndef TEXSOLVE_LIMITS_HPP
#define TEXSOLVE_LIMITS_HPP

#include <cstdint>

namespace texsolve {

    inline constexpr uint32_t kDefaultPrecisionDigits = 15;
    inline constexpr uint32_t kPrecisionHardLimit = 10000;
    inline constexpr uint32_t kDefaultMaxIterations = 10000;
    inline constexpr uint32_t kIterationHardLimit = 10000000;
    inline constexpr uint32_t kDefaultDeadlineMs = 5000;
    inline constexpr uint32_t kDeadlineHardLimit = 3600000;
    inline constexpr uint32_t kDefaultMaxInputBytes = 65536;
    inline constexpr uint32_t kInputBytesHardLimit = 16777216;
    inline constexpr uint32_t kDefaultMaxNestingDepth = 128;
    inline constexpr uint32_t kNestingDepthHardLimit = 4096;
    inline constexpr uint32_t kDefaultMaxAstNodes = 50000;
    inline constexpr uint32_t kAstNodeHardLimit = 5000000;

} // namespace texsolve

#endif
