#pragma once

#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include <nlohmann/json_fwd.hpp>

#include "BoundingBox.hpp"
#include "Result.hpp"
#include "Stroke.hpp"
#include "Transform.hpp"
#include "VectorPath.hpp"

namespace qin {

// StrokeDesc v2 的运行时预测器。拟合与样本处理留在网页编辑器中。
class StrokeDescRenderer {
 public:
  static Result<std::unique_ptr<StrokeDescRenderer>> Create(
      const nlohmann::json& descriptions);
  ~StrokeDescRenderer();

  bool Contains(std::string_view name) const;
  Result<std::vector<PathData>> Render(const std::vector<Stroke>& strokes) const;
  Result<std::optional<BoundingBox>> Measure(const std::vector<Stroke>& strokes) const;

  // Capacity-only workspace, scoped to one layout evaluation; retains no rendered results.
  class MeasureScratch {
   public:
    MeasureScratch();
    ~MeasureScratch();

   private:
    friend class StrokeDescRenderer;
    struct Storage;
    std::unique_ptr<Storage> m_storage;
  };

  Result<std::optional<BoundingBox>> Measure(const std::vector<Stroke>& strokes,
      MeasureScratch& workspace, const Transform* transform, float weight) const;

 private:
  struct Impl;
  explicit StrokeDescRenderer(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

}  // namespace qin
