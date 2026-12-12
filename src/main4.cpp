/*

Let's do both briefly: first see how the compiler boils your ObjectPool down in Release mode, then jump straight into Stage 3: Building a Cache-Friendly Mini-ECS.

Quick Look: ObjectPool in Release Assembly

When you compile with /O2 (MSVC) or -O3 (GCC), particle_pool.create(...) and particle_pool.destroy(...) inline completely into roughly 5–6 assembly instructions with zero function calls:

* create() loads free_head_ into a register, reads its first 8 bytes (next_free) into free_head_, increments active_count_, and writes x, y, z, lifetime_ms directly into the slot.
* destroy() writes the old free_head_ pointer into the first 8 bytes of ptr, updates free_head_ = ptr, and decrements active_count_.
* Takeaway: You get full RAII object construction and type safety with the exact same machine-code cost as raw C pointer manipulation.

Stage 3: Cache-Friendly Mini-ECS (AoS vs. SoA Benchmark)

In traditional Object-Oriented game engines, entities are stored as an Array of Structures (AoS)—or worse, heap-allocated polymorphic pointers (std::vector<std::unique_ptr<GameObject>>). When a physics system updates positions, the CPU pulls entire objects (including cold data like names, AI state, and mesh IDs) into the 64-byte L1 cache lines, wasting bandwidth.
Data-Oriented Design flips this into Structure of Arrays (SoA), packing identical components contiguously so hardware prefetchers and SIMD instructions (AVX2 / NEON) can stream them at peak memory bandwidth.
Replace src/main.cpp with this self-contained benchmark comparing OOP Pointer-Chasing vs. Contiguous SoA Component Storage:


Build & Run in Release Mode!

Make sure to build in Release mode so /O2 (MSVC) or -O3 (GCC) enables auto-vectorization and disables ASan instrumentation:

Windows (MSVC):

cmake --build build --config Release
.\build\Release\systems_lab.exe

Use code with caution.

Linux (GCC):

cmake -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
./build-release/systems_lab

Why the Speedup Is So Dramatic

1. Zero Pointer Chasing: std::shuffle simulates what happens after 10 minutes of gameplay when entities spawn and despawn—each unique_ptr jumps randomly across RAM, stalling the CPU waiting on main memory (~100 ns per cache miss).
2. 100% Cache-Line Utilization: In TransformSystem, every 64-byte L1 cache line holds 16 floats that are all immediately used, whereas GameObject wastes most of every cache line on padding_cold_data and its vptr.
3. __restrict + Auto-Vectorization: Telling the compiler that px and pvx don't alias lets MSVC/GCC emit 256-bit vmovups / vfmadd213ps AVX2 instructions, updating 8 floats per clock cycle.
(Note: Remember to add #include <algorithm> at the top for std::shuffle!)

Run this benchmark in Release mode and share the speedup multiplier you see on your machine! Once you've tested it, let me know if you want to:

Expand this into a Sparse-Set ECS Registry (supporting dynamic add_component<T> / remove_component<T> and variadic view<Pos, Vel>() queries)Jump to Stage 4: Lock-Free SPSC Ring Buffer with std::atomic memory ordering for embedded DMA/interrupts and game audio/render threads

Output (Debug mode):

.\build\Debug\systems_lab.exe
Entities: 200000 | Frames: 500
OOP (Heap + Virtual): 8445.81 ms
ECS (SoA + SIMD):     1764.12 ms (4.8x faster)
Checksum: 8.00

Output (Release):

.\build\Release\systems_lab.exe
Entities: 200000 | Frames: 500
OOP (Heap + Virtual): 936.57 ms
ECS (SoA + SIMD):     77.21 ms (12.1x faster)
Checksum: 8.00
 
*/

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <random>
#include <vector>
#include <algorithm>

// --- 1. Traditional OOP Approach (Pointer Chasing + Cold Data Bloat) ---
struct GameObject {
    float x, y, z;
    float vx, vy, vz;
    // Cold data rarely touched during physics updates, yet pollutes L1 cache lines:
    uint64_t id;
    uint32_t mesh_id;
    uint32_t ai_state;
    float padding_cold_data[16]; // Simulates ~64+ bytes of extra object state

    virtual ~GameObject() = default;
    virtual void update(float dt) noexcept {
        x += vx * dt;
        y += vy * dt;
        z += vz * dt;
    }
};

// --- 2. Data-Oriented ECS Approach (Contiguous Structure of Arrays) ---
struct TransformSystem {
    // Hot physics data packed tightly together with zero cold-data bloat
    std::vector<float> x, y, z;
    std::vector<float> vx, vy, vz;

    explicit TransformSystem(std::size_t count)
        : x(count, 0.0f), y(count, 0.0f), z(count, 0.0f),
          vx(count, 1.0f), vy(count, 2.0f), vz(count, 3.0f) {}

    // Auto-vectorizable tight loop (compiles to AVX2 / NEON SIMD instructions in Release)
    void update(float dt) noexcept {
        const std::size_t n = x.size();
        float* __restrict px = x.data();
        float* __restrict py = y.data();
        float* __restrict pz = z.data();
        const float* __restrict pvx = vx.data();
        const float* __restrict pvy = vy.data();
        const float* __restrict pvz = vz.data();

        for (std::size_t i = 0; i < n; ++i) {
            px[i] += pvx[i] * dt;
            py[i] += pvy[i] * dt;
            pz[i] += pvz[i] * dt;
        }
    }
};

int main() {
    constexpr std::size_t kEntityCount = 200'000;
    constexpr int kFrames = 500;
    constexpr float dt = 0.016f;

    // Setup OOP heap-allocated objects (shuffled to simulate fragmented mid-game heap)
    std::vector<std::unique_ptr<GameObject>> oop_entities;
    oop_entities.reserve(kEntityCount);
    for (std::size_t i = 0; i < kEntityCount; ++i) {
        oop_entities.push_back(std::make_unique<GameObject>());
    }
    std::mt19937 rng{42};
    std::shuffle(oop_entities.begin(), oop_entities.end(), rng);

    // Setup Data-Oriented SoA system
    TransformSystem ecs_transforms{kEntityCount};

    // --- Benchmark 1: OOP Virtual Dispatch + Cache Misses ---
    auto t1 = std::chrono::high_resolution_clock::now();
    for (int f = 0; f < kFrames; ++f) {
        for (auto& obj : oop_entities) {
            obj->update(dt);
        }
    }
    auto t2 = std::chrono::high_resolution_clock::now();

    // --- Benchmark 2: SoA Contiguous Memory + SIMD ---
    auto t3 = std::chrono::high_resolution_clock::now();
    for (int f = 0; f < kFrames; ++f) {
        ecs_transforms.update(dt);
    }
    auto t4 = std::chrono::high_resolution_clock::now();

    const double oop_ms = std::chrono::duration<double, std::milli>(t2 - t1).count();
    const double ecs_ms = std::chrono::duration<double, std::milli>(t4 - t3).count();

    std::printf("Entities: %zu | Frames: %d\n", kEntityCount, kFrames);
    std::printf("OOP (Heap + Virtual): %.2f ms\n", oop_ms);
    std::printf("ECS (SoA + SIMD):     %.2f ms (%.1fx faster)\n", ecs_ms, oop_ms / ecs_ms);

    // Prevent compiler from optimizing away the loops
    std::printf("Checksum: %.2f\n", oop_entities[0]->x + ecs_transforms.x[0]);
    return 0;
}

