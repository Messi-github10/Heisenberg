#pragma once

#include <RenderEngine/ImageOperatorSystem/OperatorPreparation/OperatorPreparation.hpp>
#include <RenderEngine/ImageOperatorSystem/OperatorRequirements/OperatorRequirements.hpp>
#include <RenderEngine/RenderGraph/GraphExecutor/PassContext.hpp>

#include <span>

namespace heisenberg::ImageOperatorSystem {

using Images = std::vector<rg::GraphResourceHandle>;

struct ExpansionContext {
    rg::GraphBuilder& graph;
    // Supply GraphRequest::parameters. The backend fills in pipelines by program ID.
    std::map<rg::PassId, rg::PassParameters>& parameters;
    Images inputs; // Port order, then increasing frame offset within each port.
    std::vector<ImageSpec> outputs;

    rg::GraphResourceHandle compute(
        std::string name,
        const std::string& program,
        const Images& reads,
        const ImageSpec& target,
        std::span<const std::byte> constants = {}
    ) const;
};

class ImageOperator {
  public:
    virtual ~ImageOperator() = default;
    virtual const OperatorDefinition& definition() const = 0;
    PreparedOperator prepare(const OperatorInstance&, PreparationContext = {}) const;
    virtual ImageRequirements requirements(const PreparedOperator&) const = 0;
    virtual ResolvedRequirements resolve(const PreparedOperator&, const ImageSpec& reference) const;

    // The caller marks only final results with GraphBuilder::output.
    Images expand(const PreparedOperator&, const ExpansionContext&) const;

  protected:
    virtual bool isBypass(const ParameterValues&) const {
        return false;
    }

    virtual std::string program(const ParameterValues&, PreparationContext) const {
        return definition().id;
    }

    virtual Images build(const PreparedOperator&, const ExpansionContext&) const = 0;
};

} // namespace heisenberg::ImageOperatorSystem
