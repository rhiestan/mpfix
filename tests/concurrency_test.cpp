// Copyright 2026 The mpfix Authors
// SPDX-License-Identifier: Apache-2.0 OR BSD-3-Clause

// Many threads in the library at once, to run under ThreadSanitizer
// (-DMPFIX_SANITIZE=thread). The shared state is what is built on first use:
// the tables of the elementary functions, the powers of ten of the text
// conversions, and pi, whose longer values are cached behind a mutex. The
// threads start together on a cold process, so they race to build it, and
// their results must equal those of one thread. ctest runs each test in its
// own process; run by hand, only the first test of a kind starts cold.

#include <gtest/gtest.h>

#include <atomic>
#include <charconv>
#include <cstddef>
#include <string>
#include <thread>
#include <vector>

#include "mpfix/charconv.h"
#include "mpfix/complex.h"
#include "mpfix/double_math.h"
#include "mpfix/float.h"
#include "mpfix/math.h"

namespace {

constexpr int kThreads = 8;

// Runs work(thread, results) on kThreads threads released together, then once
// per thread number on this thread, and expects the same results. Thread t
// starts at its own place in the work, so that different first uses collide.
template <class Work>
void ExpectSameAsSerial(const Work& work) {
  std::vector<std::vector<std::string>> concurrent(kThreads);
  std::atomic<int> waiting{kThreads};
  std::vector<std::thread> threads;
  threads.reserve(kThreads);
  for (int t = 0; t < kThreads; ++t) {
    threads.emplace_back([&, t] {
      waiting.fetch_sub(1);
      while (waiting.load() != 0) std::this_thread::yield();
      work(t, concurrent[static_cast<std::size_t>(t)]);
    });
  }
  for (std::thread& thread : threads) thread.join();
  for (int t = 0; t < kThreads; ++t) {
    std::vector<std::string> serial;
    work(t, serial);
    EXPECT_FALSE(serial.empty());
    EXPECT_EQ(concurrent[static_cast<std::size_t>(t)], serial)
        << "thread " << t;
  }
}

// Calls fn(i) for i in [0, count), starting at the thread's own i.
template <class Fn>
void Rotated(int thread, int count, const Fn& fn) {
  for (int i = 0; i < count; ++i) fn((i + thread) % count);
}

// The exact value, as hexadecimal text, which uses no shared state.
template <class F>
std::string Hex(const F& x) {
  char buffer[512];
  const auto result = mpfix::to_chars(buffer, buffer + sizeof(buffer), x,
                                      std::chars_format::hex);
  return std::string(buffer, result.ptr);
}

template <class F>
void Functions(int thread, std::vector<std::string>& results) {
  constexpr int kCount = 12;
  std::vector<std::string> values(kCount);
  Rotated(thread, kCount, [&](int i) {
    const F x = F(3) / F(7);
    const F big = F(100) / F(3);
    mpfix::Context context{mpfix::Rounding::kUp};
    F y;
    switch (i) {
      case 0: y = exp(x, context); break;
      case 1: y = log(big, context); break;
      case 2: y = sin(big, context); break;
      case 3: y = tan(x, context); break;
      case 4: y = atan(x, context); break;
      case 5: y = pow(big, x, context); break;
      case 6: y = erf(x, context); break;
      case 7: y = erfc(big, context); break;
      case 8: y = tgamma(big, context); break;
      case 9: y = lgamma(x, context); break;
      case 10: y = sinh(x, context); break;
      default: y = mpfix::pi<F>(context); break;
    }
    values[static_cast<std::size_t>(i)] =
        Hex(y) + " " + std::to_string(context.flags);
  });
  results = values;
}

TEST(Concurrency, FunctionsBinary128) {
  ExpectSameAsSerial(Functions<mpfix::binary128>);
}

TEST(Concurrency, FunctionsBinary256) {
  ExpectSameAsSerial(Functions<mpfix::binary256>);
}

TEST(Concurrency, FunctionsBinary512) {
  ExpectSameAsSerial(Functions<mpfix::binary512>);
}

// Arguments that need more bits of 2/pi than the base value, so the cache
// behind the mutex grows while other threads read from it.
TEST(Concurrency, LargeTrigonometricArguments) {
  using F = mpfix::binary256;
  ExpectSameAsSerial([](int thread, std::vector<std::string>& results) {
    constexpr int kCount = 6;
    std::vector<std::string> values(kCount);
    Rotated(thread, kCount, [&](int i) {
      const F x = F::PowerOfTwo(40000 + 30000 * i) * (F(5) / F(3));
      values[static_cast<std::size_t>(i)] = Hex(sin(x)) + " " + Hex(cos(x));
    });
    results = values;
  });
}

// Printing and parsing: shortest, a given number of digits, whose bounds each
// thread keeps for the count of its last call, and large decimal exponents.
TEST(Concurrency, TextConversions) {
  using F = mpfix::binary128;
  using G = mpfix::binary512;
  ExpectSameAsSerial([](int thread, std::vector<std::string>& results) {
    constexpr int kCount = 40;
    std::vector<std::string> values(kCount);
    Rotated(thread, kCount, [&](int i) {
      const F x = F::PowerOfTwo(401 * (i - 20)) * (F(1) / F(3));
      const G y = G::PowerOfTwo(97 * (i - 20)) * (G(2) / G(7));
      std::string text = to_string(x) + " " + to_string(y);
      char buffer[256];
      const auto result =
          mpfix::to_chars(buffer, buffer + sizeof(buffer), y,
                          std::chars_format::scientific, 5 + (i + thread) % 3);
      text += " " + Hex(mpfix::from_string<G>(std::string(buffer, result.ptr)));
      text += " " + Hex(mpfix::from_string<F>(to_string(x)));
      values[static_cast<std::size_t>(i)] = text;
    });
    results = values;
  });
}

TEST(Concurrency, ComplexAndDouble) {
  using F = mpfix::binary128;
  ExpectSameAsSerial([](int thread, std::vector<std::string>& results) {
    constexpr int kCount = 8;
    std::vector<std::string> values(kCount);
    Rotated(thread, kCount, [&](int i) {
      const mpfix::Complex<F> z(F(i + 1) / F(7), F(2) / F(3));
      const mpfix::Complex<F> a = exp(z);
      const mpfix::Complex<F> b = log(z);
      const double x = (i + 1) / 7.0;
      values[static_cast<std::size_t>(i)] =
          Hex(a.real()) + " " + Hex(a.imag()) + " " + Hex(b.real()) + " " +
          Hex(b.imag()) + " " + Hex(mpfix::binary64(mpfix::exp(x))) + " " +
          Hex(mpfix::binary64(mpfix::sin(x))) + " " +
          Hex(mpfix::binary64(mpfix::tgamma(x))) + " " +
          Hex(mpfix::binary64(mpfix::lgamma(x)));
    });
    results = values;
  });
}

}  // namespace
