#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <memory>
#include <tuple>
#include <utility>
#include <vector>

using Entity = uint32_t;
constexpr Entity kNullEntity = std::numeric_limits<Entity>::max();

// ============================================================================
// 1. RTTI-Free Type ID Generator (Works cleanly under -fno-rtti / /GR-)
// ============================================================================
class TypeIdGenerator {
    static inline std::size_t counter_ = 0;
public:
    template <typename T>
    static std::size_t id() noexcept {
        // Each template instantiation gets its own unique static variable
        static const std::size_t type_id = counter_++;
        return type_id;
    }
};

// ============================================================================
// 2. Type-Erased Pool Interface (Allows Registry to destroy components generically)
// ============================================================================
struct IPool {
    virtual ~IPool() = default;
    virtual void remove_if_exists(Entity e) noexcept = 0;
    [[nodiscard]] virtual bool contains(Entity e) const noexcept = 0;
    [[nodiscard]] virtual std::size_t size() const noexcept = 0;
};

// ============================================================================
// 3. Sparse-Set Component Pool<T>
// ============================================================================
template <typename T>
class ComponentPool final : public IPool {
public:
    template <typename... Args>
    T& emplace(Entity e, Args&&... args) {
        assert(!contains(e) && "Entity already has this component");

        if (e >= sparse_.size()) {
            sparse_.resize(static_cast<std::size_t>(e) + 1, kNullEntity);
        }

        const auto dense_idx = static_cast<uint32_t>(dense_entities_.size());
        sparse_[e] = dense_idx;
        dense_entities_.push_back(e);
        return data_.emplace_back(std::forward<Args>(args)...);
    }

    void remove_if_exists(Entity e) noexcept override {
        if (!contains(e)) return;

        // Swap-and-Pop to keep dense arrays 100% contiguous in O(1)
        const uint32_t removed_idx = sparse_[e];
        const uint32_t last_idx    = static_cast<uint32_t>(dense_entities_.size() - 1);
        const Entity   last_entity = dense_entities_[last_idx];

        if (removed_idx != last_idx) {
            dense_entities_[removed_idx] = last_entity;
            data_[removed_idx]           = std::move(data_[last_idx]);
            sparse_[last_entity]         = removed_idx;
        }

        dense_entities_.pop_back();
        data_.pop_back();
        sparse_[e] = kNullEntity;
    }

    [[nodiscard]] bool contains(Entity e) const noexcept override {
        return e < sparse_.size() && sparse_[e] != kNullEntity;
    }

    [[nodiscard]] T& get(Entity e) noexcept {
        assert(contains(e));
        return data_[sparse_[e]];
    }

    [[nodiscard]] const std::vector<Entity>& entities() const noexcept {
        return dense_entities_;
    }

    [[nodiscard]] std::size_t size() const noexcept override {
        return dense_entities_.size();
    }

private:
    std::vector<uint32_t> sparse_;         // Entity -> Dense index
    std::vector<Entity>   dense_entities_; // Dense index -> Entity
    std::vector<T>        data_;           // Dense index -> Packed component T
};

// ============================================================================
// 4. ECS Registry with Variadic Template Multi-Component Iteration
// ============================================================================
class Registry {
public:
    Entity create() {
        if (!free_entities_.empty()) {
            Entity e = free_entities_.back();
            free_entities_.pop_back();
            return e;
        }
        return next_entity_++;
    }

    void destroy(Entity e) noexcept {
        for (auto& pool : pools_) {
            if (pool) {
                pool->remove_if_exists(e);
            }
        }
        free_entities_.push_back(e);
    }

    template <typename T, typename... Args>
    T& emplace(Entity e, Args&&... args) {
        return assure_pool<T>().emplace(e, std::forward<Args>(args)...);
    }

    template <typename T>
    void remove(Entity e) noexcept {
        if (auto* p = get_pool<T>()) {
            p->remove_if_exists(e);
        }
    }

    template <typename T>
    [[nodiscard]] T& get(Entity e) noexcept {
        auto* p = get_pool<T>();
        assert(p && p->contains(e));
        return p->get(e);
    }

    // Iterate over all entities that possess ALL requested Components...
    // Optimization: Finds the SMALLEST component pool and iterates only its dense list!
    template <typename... Components, typename Func>
    void each(Func&& func) {
        static_assert(sizeof...(Components) > 0, "Must query at least one component");

        // Fetch pointers to all requested component pools
        std::tuple<ComponentPool<Components>*...> pools{get_pool<Components>()...};

        // If any component type has never been registered, zero entities can match
        if ((... || (std::get<ComponentPool<Components>*>(pools) == nullptr))) {
            return;
        }

        // Pick the smallest dense entity array to minimize intersection checks
        const std::vector<Entity>* smallest_entities = nullptr;
        std::size_t min_size = std::numeric_limits<std::size_t>::max();

        auto check_smallest = [&](auto* pool) {
            if (pool->size() < min_size) {
                min_size = pool->size();
                smallest_entities = &pool->entities();
            }
        };
        (check_smallest(std::get<ComponentPool<Components>*>(pools)), ...);

        // Iterate the smallest dense array and invoke callback on matches
        for (Entity e : *smallest_entities) {
            if ((... && std::get<ComponentPool<Components>*>(pools)->contains(e))) {
                func(e, std::get<ComponentPool<Components>*>(pools)->get(e)...);
            }
        }
    }

private:
    template <typename T>
    ComponentPool<T>* get_pool() noexcept {
        const std::size_t id = TypeIdGenerator::id<T>();
        if (id >= pools_.size()) return nullptr;
        return static_cast<ComponentPool<T>*>(pools_[id].get());
    }

    template <typename T>
    ComponentPool<T>& assure_pool() {
        const std::size_t id = TypeIdGenerator::id<T>();
        if (id >= pools_.size()) {
            pools_.resize(id + 1);
        }
        if (!pools_[id]) {
            pools_[id] = std::make_unique<ComponentPool<T>>();
        }
        return *static_cast<ComponentPool<T>*>(pools_[id].get());
    }

    Entity next_entity_ = 0;
    std::vector<Entity> free_entities_;
    std::vector<std::unique_ptr<IPool>> pools_;
};

// ============================================================================
// 5. Demo Game Simulation
// ============================================================================
struct Position { float x, y; };
struct Velocity { float vx, vy; };
struct EnemyTag {}; // Zero-size tag component!

int main() {
    Registry reg;

    // Spawn 1,000 static trees (Position only)
    for (int i = 0; i < 1000; ++i) {
        Entity tree = reg.create();
        reg.emplace<Position>(tree, static_cast<float>(i), 0.0f);
    }

    // Spawn 3 moving enemies (Position + Velocity + EnemyTag)
    for (int i = 0; i < 3; ++i) {
        Entity enemy = reg.create();
        reg.emplace<Position>(enemy, 10.0f * i, 5.0f);
        reg.emplace<Velocity>(enemy, 2.0f, -1.0f);
        reg.emplace<EnemyTag>(enemy);
    }

    // Destroy the middle enemy to verify O(1) swap-and-pop compaction
    reg.destroy(1001);

    // Physics system: automatically loops ONLY over the 2 remaining entities
    // that have BOTH Position and Velocity (skips all 1,000 trees instantly!)
    constexpr float dt = 0.5f;
    reg.each<Position, Velocity>([dt](Entity e, Position& pos, const Velocity& vel) {
        pos.x += vel.vx * dt;
        pos.y += vel.vy * dt;
        std::printf("Updated Entity %u -> Pos(%.1f, %.1f)\n", e, pos.x, pos.y);
    });

    return 0;
}
