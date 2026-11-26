#pragma once

/// A minimal test harness, so that the tests need nothing beyond the standard library.
///
///   CYPS_TEST(name) { ... }   defines and registers a test case
///   CYPS_CHECK(expr)          records a failure and continues; safe on any thread
///   CYPS_REQUIRE(expr)        records a failure and abandons the test; main test thread only

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <string>
#include <system_error>
#include <vector>

namespace cypstest {

struct TestCase {
    const char *name;
    void (*run)();
};

inline std::vector<TestCase> &registry() {
    static std::vector<TestCase> cases;
    return cases;
}

inline std::atomic<int> &failureCount() {
    static std::atomic<int> count{0};
    return count;
}

struct Registrar {
    Registrar(const char *name, void (*run)()) { registry().push_back({name, run}); }
};

/// Thrown by CYPS_REQUIRE to leave the current test.
struct AbortTest {};

inline void reportFailure(const char *file, int line, const char *expression) {
    failureCount().fetch_add(1);
    std::fprintf(stderr, "    FAILED %s:%d: %s\n", file, line, expression);
}

/// Shared state between a test and the callbacks that run on other threads: mutate it with
/// update(), wait for a condition on it with waitFor().
class Monitor {
public:
    template <class Fn>
    void update(Fn &&fn) {
        {
            std::lock_guard lock(mutex_);
            fn();
        }
        changed_.notify_all();
    }

    /// Waits until `predicate` holds. Returns false on timeout.
    template <class Predicate>
    [[nodiscard]] bool waitFor(Predicate &&predicate,
                               std::chrono::milliseconds timeout = std::chrono::seconds{20}) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, timeout, predicate);
    }

    template <class Fn>
    [[nodiscard]] auto read(Fn &&fn) {
        std::lock_guard lock(mutex_);
        return fn();
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
};

/// A directory of its own under the system temporary directory, removed with everything in it
/// when the object goes out of scope.
class TempDir {
public:
    explicit TempDir(const std::string &label) {
        static std::atomic<unsigned> counter{0};
        std::random_device device;
        const std::string name = "cypsend-test-" + label + "-" + std::to_string(device()) + "-" +
                                 std::to_string(counter.fetch_add(1));
        path_ = std::filesystem::temp_directory_path() / name;
        std::filesystem::create_directories(path_);
    }

    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }

    TempDir(const TempDir &) = delete;
    TempDir &operator=(const TempDir &) = delete;

    [[nodiscard]] const std::filesystem::path &path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

/// Deterministic bytes that no compressor can shrink.
inline std::vector<std::uint8_t> randomBytes(std::size_t size, std::uint64_t seed) {
    std::vector<std::uint8_t> bytes(size);
    std::uint64_t state = seed * 0x9E3779B97F4A7C15ULL + 0x1234567ULL;
    for (std::size_t i = 0; i < size; ++i) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        bytes[i] = static_cast<std::uint8_t>(state >> 32);
    }
    return bytes;
}

/// Deterministic bytes that compress well: lines of text with a little variation.
inline std::vector<std::uint8_t> textBytes(std::size_t size, std::uint64_t seed) {
    static const char *const kWords[] = {"transfer", "block",  "manifest", "bitfield", "resume",
                                         "stream",   "hasher", "session",  "offer",    "peer"};
    std::vector<std::uint8_t> bytes;
    bytes.reserve(size + 16);
    std::uint64_t state = seed + 1;
    while (bytes.size() < size) {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        const char *word = kWords[(state >> 33) % 10];
        for (const char *c = word; *c != '\0'; ++c) {
            bytes.push_back(static_cast<std::uint8_t>(*c));
        }
        bytes.push_back(static_cast<std::uint8_t>((state >> 40) % 7 == 0 ? '\n' : ' '));
    }
    bytes.resize(size);
    return bytes;
}

inline void writeFile(const std::filesystem::path &path, const std::vector<std::uint8_t> &bytes) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

inline std::vector<std::uint8_t> readFile(const std::filesystem::path &path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

} // namespace cypstest

#define CYPS_TEST(name)                                                                                      \
    static void name();                                                                                      \
    static const ::cypstest::Registrar cypstest_registrar_##name{#name, &name};                              \
    static void name()

#define CYPS_CHECK(expression)                                                                               \
    do {                                                                                                     \
        if (!(expression)) {                                                                                 \
            ::cypstest::reportFailure(__FILE__, __LINE__, #expression);                                      \
        }                                                                                                    \
    } while (false)

#define CYPS_REQUIRE(expression)                                                                             \
    do {                                                                                                     \
        if (!(expression)) {                                                                                 \
            ::cypstest::reportFailure(__FILE__, __LINE__, #expression);                                      \
            throw ::cypstest::AbortTest{};                                                                   \
        }                                                                                                    \
    } while (false)
