#pragma once
#include <cstdint>
#include <random>
#include <vector>

inline std::vector<int> decodeTargets(int count) {
    std::vector<int> targets{240, 30, 31, 30, 299, 0, 59, 60, 61};
    std::mt19937 random(42);
    for (int i = 0; i < count; ++i) targets.push_back(static_cast<int>(random() % 300));
    return targets;
}

inline uint64_t checksum(const uint8_t* bytes, size_t size) {
    uint64_t hash = 14695981039346656037ull;
    for (size_t i = 0; i < size; ++i) hash = (hash ^ bytes[i]) * 1099511628211ull;
    return hash;
}
