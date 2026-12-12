#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <limits>
#include <memory>
#include <tuple>
#include <utility>
#include <vector>

struct Entity {
    static constexpr uint32_t kIndexBits   = 20;
    static constexpr uint32_t kVersionBits = 12;

    static constexpr uint32_t kIndexMask   = (1u << kIndexBits) - 1u;
    static constexpr uint32_t kVersionMask = (1u << kVersionBits) - 1u;
    static constexpr uint32_t kNullRaw     = std::numeric_limits<uint32_t>::max();

    uint32_t raw = kNullRaw;

    constexpr Entity() noexcept = default;
    constexpr Entity(uint32_t index, uint32_t version) noexcept
        : raw(((index & kIndexMask) << kVersionBits) | (version & kVersionMask)) {}

    [[nodiscard]] constexpr uint32_t index() const noexcept {
        return (raw >> kVersionBits) & kIndexMask;
    }

    [[nodiscard]] constexpr uint32_t version() const noexcept {
        return raw & kVersionMask;
    }

    [[nodiscard]] constexpr bool is_null() const noexcept {
        return raw == kNullRaw;
    }

    constexpr bool operator==(const Entity&) const noexcept = default;
};

constexpr Entity kNullEntity{};

class TypeIdGenerator {
    static inline std::size_t counter_ = 0;
public:
    template <typename T>
    static std::size_t id() noexcept {
        static const std::size_t type_id = counter_++;
        return type_id;
    }
};

struct IPool {
    virtual ~IPool() = default;
    virtual void remove_if_exists(uint32_t entity_index) noexcept = 0;
    [[nodiscard]] virtual bool contains(uint32_t entity_index) const noexcept = 0;
    [[nodiscard]] virtual std::size_t size() const noexcept = 0;
};

template <typename T>
class ComponentPool final : public IPool {
    static constexpr uint32_t kInvalidDense = std::numeric_limits<uint32_t>::max();

public:
    template <typename... Args>
    T& emplace(Entity e, Args&&... args) {
        const uint32_t idx = e.index();
        assert(!contains(idx) && "Entity already has this component");

        if (std::greater_equal<std::size_t>{}(idx, sparse_.size())) {
            sparse_.resize(static_cast<std::size_t>(idx) + 1, kInvalidDense);
        }

        const auto dense_idx = static_cast<uint32_t>(dense_entities_.size());
        sparse_[idx] = dense_idx;
        dense_entities_.push_back(e);
        return data_.emplace_back(std::forward<Args>(args)...);
    }

    void remove_if_exists(uint32_t entity_index) noexcept override {
        if (!contains(entity_index)) return;

        const uint32_t removed_dense = sparse_[entity_index];
        const uint32_t last_dense    = static_cast<uint32_t>(dense_entities_.size() - 1);
        const Entity   last_entity   = dense_entities_[last_dense];

        if (removed_dense != last_dense) {
            dense_entities_[removed_dense] = last_entity;
            data_[removed_dense]           = std::move(data_[last_dense]);
            sparse_[last_entity.index()]   = removed_dense;
        }

        dense_entities_.pop_back();
        data_.pop_back();
        sparse_[entity_index] = kInvalidDense;
    }

    [[nodiscard]] bool contains(uint32_t entity_index) const noexcept override {
        return std::less<std::size_t>{}(entity_index, sparse_.size()) &&
               sparse_[entity_index] != kInvalidDense;
    }

    [[nodiscard]] T& get(uint32_t entity_index) noexcept {
        assert(contains(entity_index));
        return data_[sparse_[entity_index]];
    }

    [[nodiscard]] const std::vector<Entity>& entities() const noexcept {
        return dense_entities_;
    }

    [[nodiscard]] std::size_t size() const noexcept override {
        return dense_entities_.size();
    }

private:
    std::vector<uint32_t> sparse_;
    std::vector<Entity>   dense_entities_;
    std::vector<T>        data_;
};

class Registry {
public:
    [[nodiscard]] Entity create() {
        if (!free_indices_.empty()) {
            const uint32_t idx = free_indices_.back();
            free_indices_.pop_back();
            return Entity{idx, versions_[idx]};
        }

        const auto idx = static_cast<uint32_t>(versions_.size());
        assert(std::less_equal<uint32_t>{}(idx, Entity::kIndexMask) && "Exceeded 20-bit limit");
        versions_.push_back(0);
        return Entity{idx, 0};
    }

    [[nodiscard]] bool valid(Entity e) const noexcept {
        const uint32_t idx = e.index();
        return !e.is_null() &&
               std::less<std::size_t>{}(idx, versions_.size()) &&
               versions_[idx] == e.version();
    }

    void destroy(Entity e) noexcept {
        if (!valid(e)) {
            return;
        }

        const uint32_t idx = e.index();
        for (auto& pool : pools_) {
            if (pool) {
                pool->remove_if_exists(idx);
            }
        }

        versions_[idx] = (versions_[idx] + 1u) & Entity::kVersionMask;
        free_indices_.push_back(idx);
    }

    template <typename T, typename... Args>
    T& emplace(Entity e, Args&&... args) {
        assert(valid(e) && "Cannot emplace component onto a dead/stale Entity handle");
        return assure_pool<T>().emplace(e, std::forward<Args>(args)...);
    }

    template <typename T>
    [[nodiscard]] T& get(Entity e) noexcept {
        assert(valid(e) && "Cannot access component of a dead/stale Entity handle");
        auto* p = get_pool<T>();
        assert(p && p->contains(e.index()));
        return p->get(e.index());
    }

    template <typename... Components, typename Func>
    void each(Func&& func) {
        static_assert(sizeof...(Components) > 0, "Must query at least one component");

        std::tuple<ComponentPool<Components>*...> pools{get_pool<Components>()...};
        if ((... || (std::get<ComponentPool<Components>*>(pools) == nullptr))) {
            return;
        }

        const std::vector<Entity>* smallest_entities = nullptr;
        std::size_t min_size = std::numeric_limits<std::size_t>::max();

        auto check_smallest = [&](auto* pool) {
            if (std::less<std::size_t>{}(pool->size(), min_size)) {
                min_size = pool->size();
                smallest_entities = &pool->entities();
            }
        };
        (check_smallest(std::get<ComponentPool<Components>*>(pools)), ...);

        for (Entity e : *smallest_entities) {
            const uint32_t idx = e.index();
            if ((... && std::get<ComponentPool<Components>*>(pools)->contains(idx))) {
                func(e, std::get<ComponentPool<Components>*>(pools)->get(idx)...);
            }
        }
    }

private:
    template <typename T>
    ComponentPool<T>* get_pool() noexcept {
        const std::size_t id = TypeIdGenerator::id<T>();
        if (std::greater_equal<std::size_t>{}(id, pools_.size())) return nullptr;
        return static_cast<ComponentPool<T>*>(pools_[id].get());
    }

    template <typename T>
    ComponentPool<T>& assure_pool() {
        const std::size_t id = TypeIdGenerator::id<T>();
        if (std::greater_equal<std::size_t>{}(id, pools_.size())) {
            pools_.resize(id + 1);
        }
        if (!pools_[id]) {
            pools_[id] = std::make_unique<ComponentPool<T>>();
        }
        return *static_cast<ComponentPool<T>*>(pools_[id].get());
    }

    std::vector<uint32_t> versions_;
    std::vector<uint32_t> free_indices_;
    std::vector<std::unique_ptr<IPool>> pools_;
};

struct Position { float x, y; };
struct HomingMissile { Entity target; };

int main() {
    Registry reg;

    Entity enemy = reg.create();
    reg.emplace<Position>(enemy, 100.0f, 50.0f);

    Entity missile = reg.create();
    reg.emplace<Position>(missile, 0.0f, 0.0f);
    reg.emplace<HomingMissile>(missile, enemy);

    std::printf("Enemy spawned   -> Index: %u | Version: %u | Valid: %s\n",
                enemy.index(), enemy.version(), reg.valid(enemy) ? "true" : "false");

    reg.destroy(enemy);

    Entity potion = reg.create();
    reg.emplace<Position>(potion, 25.0f, 25.0f);

    std::printf("Potion spawned  -> Index: %u | Version: %u | Valid: %s\n",
                potion.index(), potion.version(), reg.valid(potion) ? "true" : "false");

    const Entity saved_target = reg.get<HomingMissile>(missile).target;
    std::printf("Missile target  -> Index: %u | Version: %u | Still Valid: %s\n",
                saved_target.index(), saved_target.version(),
                reg.valid(saved_target) ? "true" : "false (Target lost!)");

    return 0;
}