#pragma once

#include <RenderEngine/ImageOperatorSystem/OperatorExpansion/ImageOperator.hpp>

#include <map>
#include <functional>
#include <string_view>
#include <memory>

namespace heisenberg::ImageOperatorSystem {

class OperatorRegistry {
  public:
    void registerOperator(std::shared_ptr<const ImageOperator>);
    const ImageOperator& find(std::string_view id, uint32_t version = 1) const;
    std::vector<std::reference_wrapper<const OperatorDefinition>>
    definitions(std::optional<OperatorCategory> category = {}) const;
    OperatorInstance create(std::string_view id, uint32_t version = 1) const;
    PreparedOperator prepare(const OperatorInstance&, PreparationContext = {}) const;

  private:
    std::map<std::pair<std::string, uint32_t>, std::shared_ptr<const ImageOperator>> operators_;
};

void registerBuiltInOperators(OperatorRegistry&);

} // namespace heisenberg::ImageOperatorSystem
