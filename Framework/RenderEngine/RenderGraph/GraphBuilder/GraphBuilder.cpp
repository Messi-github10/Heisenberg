#include "GraphBuilder.hpp"

namespace heisenberg::RenderGraph {

PassBuilder GraphBuilder::addPass(PassDescriptor d, Record record) {
    auto id = graph_.add(std::move(d));
    recorders_.push_back(std::move(record));
    return {*this, id};
}

GraphResourceHandle GraphBuilder::create(std::string name, ResourceSpec d, ImageContract c, bool alias) {
    return graph_.create({std::move(name), d, Source::Transient, std::move(c), false, alias});
}

GraphResourceHandle
GraphBuilder::import(std::string name, ResourceSpec d, ImageContract c, bool initialized) {
    return graph_.create({std::move(name), d, Source::Imported, std::move(c), initialized, false});
}

GraphResourceHandle
GraphBuilder::persistent(std::string name, ResourceSpec d, ImageContract c, bool initialized) {
    return graph_.create({std::move(name), d, Source::Persistent, std::move(c), initialized, false});
}

GraphResourceHandle GraphBuilder::externalOutput(GraphResourceHandle h) {
    auto node = graph_.index(h);
    auto& d = graph_.resources_.at(h.id);
    if (d.source != Source::Transient || graph_.versions_.at(h.id).size() != 2 || h.version != 1 ||
        graph_.nodes_.at(node).inPlace) {
        throw std::invalid_argument("External output needs a single, independent write");
    }
    if (d.type() != ResourceType::Image) {
        throw std::invalid_argument("External image output must be a texture");
    }
    d.source = Source::Imported;
    d.allowAlias = false;
    graph_.nodes_.at(node).inPlace = true;
    output(h);
    return graph_.base(h.id);
}

void GraphBuilder::output(GraphResourceHandle h) {
    auto id = graph_.index(h);
    auto& outputs = graph_.outputs_;
    if (std::ranges::find(outputs, id) == outputs.end()) {
        outputs.push_back(id);
    }
}

void PassBuilder::read(GraphResourceHandle h, hw::Access state, Range range, hw::Usage usage) {
    if (writes(state)) {
        throw std::invalid_argument("Expected read access");
    }
    graph_.graph_.access(id_, h, state, range, usage);
}

GraphResourceHandle PassBuilder::write(GraphResourceHandle h, hw::Access state, Range range) {
    if (reads(state)) {
        throw std::invalid_argument("Expected write access");
    }
    return graph_.graph_.access(id_, h, state, range, {});
}

GraphResourceHandle PassBuilder::readWrite(GraphResourceHandle h, Range range) {
    return graph_.graph_.access(id_, h, hw::Access::ComputeReadWrite, range, {});
}

void PassBuilder::after(PassId before) {
    graph_.graph_.connect(before, id_);
}

void PassBuilder::record(Record fn) {
    graph_.recorders_.at(id_) = std::move(fn);
}

} // namespace heisenberg::RenderGraph
