// The mean and the standard deviation as Python's statistics module gives
// them. That module does not add floats up: it works with the values as
// exact fractions and rounds once at the end, so its mean is the float
// nearest the true mean of the values and its stdev the float nearest the
// true square root of their true variance. The same is done here, with whole
// numbers as long as the values need.
//
// For finite values; with one that is not, the answer is "not a number".

#ifndef RTK_BASE_PYSTATS_H
#define RTK_BASE_PYSTATS_H

#include <span>

namespace rtk::pystats {

// statistics.mean(values). Not a number for no values.
double mean(std::span<const double> values);

// statistics.stdev(values): of a sample (the squares are divided by n - 1).
// Not a number for fewer than two values.
double stdev(std::span<const double> values);

// math.fsum(values): the true sum of the values, rounded once (a half to the
// even neighbour). For finite values.
double fsum(std::span<const double> values);

// The built-in sum(values) of floats, as Python does it from 3.12 on: added
// up from left to right with the rounding error of every step carried along
// and added in once at the end (Neumaier's sum). Not fsum: the carried
// error is itself a rounded number.
double builtin_sum(std::span<const double> values);

// statistics.fmean(values): fsum(values) / len(values), so rounded twice,
// unlike mean(). Not a number for no values.
double fmean(std::span<const double> values);

// statistics.median(values): the middle value of the sorted values, the
// plain average of the two middle ones for an even count. Not a number for
// no values.
double median(std::span<const double> values);

} // namespace rtk::pystats

#endif
