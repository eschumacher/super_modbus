#pragma once
// Internal: the units of a server, by unit id.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>
#include "super_modbus/core/byte_order.hpp"
#include "super_modbus/core/data_model.hpp"
#include "super_modbus/core/server.hpp"

namespace supermb {
namespace detail {

/** @brief Any number of units, added and removed while the server runs, each found in one step. */
class UnitList final : public core::UnitMap {
 public:
  core::Unit *Find(uint8_t unit_id) override { return by_id_[unit_id]; }
  core::Unit *At(size_t index) override { return index < units_.size() ? units_[index].unit.get() : nullptr; }

  /** @return false if a unit has that id already */
  bool Add(uint8_t unit_id, core::DataModel &model, ByteOrder order) {
    if (by_id_[unit_id] != nullptr) {
      return false;
    }
    units_.push_back(Entry{unit_id, std::make_unique<core::Unit>(model, order)});
    by_id_[unit_id] = units_.back().unit.get();
    return true;
  }

  /** @return false if no unit has that id */
  bool Remove(uint8_t unit_id) {
    if (by_id_[unit_id] == nullptr) {
      return false;
    }
    by_id_[unit_id] = nullptr;
    units_.erase(
        std::remove_if(units_.begin(), units_.end(), [unit_id](const Entry &entry) { return entry.id == unit_id; }),
        units_.end());
    return true;
  }

  [[nodiscard]] size_t Size() const noexcept { return units_.size(); }

 private:
  struct Entry {
    uint8_t id;
    std::unique_ptr<core::Unit> unit;
  };
  std::vector<Entry> units_;               // in the order they were added
  std::array<core::Unit *, 256> by_id_{};  // the same, for a request to find its unit in one step
};

}  // namespace detail
}  // namespace supermb
