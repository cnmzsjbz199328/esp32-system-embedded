#ifndef CORE_CONSTANTS_H
#define CORE_CONSTANTS_H

#include <cmath>

namespace core {

#if defined(SOLAR_FORCE_FLOAT)
using scalar_t = float;
#else
using scalar_t = double;
#endif

constexpr scalar_t PI = 3.14159265358979323846;
constexpr scalar_t TWO_PI = 2.0 * PI;

} // namespace core

#endif // CORE_CONSTANTS_H
