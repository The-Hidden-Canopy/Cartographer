#pragma once

#include <cstdint>

namespace carto::production {

constexpr std::uintmax_t kMaxPreparedProductBytes = 512U * 1024U * 1024U;
constexpr std::uintmax_t kMaxPreparedRevisionBytes = 1024U * 1024U * 1024U;

} // namespace carto::production
