#include <Composition/EffectGraph/EffectGraph.hpp>
#include <gtest/gtest.h>
#include <sstream>

namespace heisenberg::effects {
namespace {

constexpr auto project = R"({
    "version":1,
    "nodes":[{"id":1,"type":"input"},{"id":2,"type":"output"},
             {"id":7,"filterId":"grade_exposure_acescg","parameters":{"exposure":1.25},
              "position":{"x":5,"y":8}},
             {"id":9,"type":"grade_gaussian_blur_acescg","parameters":{"blurRadius":3}}],
    "edges":[
        {"output":{"nodeId":1,"pinIndex":0},"input":{"nodeId":7,"pinIndex":0}},
        {"output":{"nodeId":7,"pinIndex":0},"input":{"nodeId":9,"pinIndex":0}},
        {"output":{"nodeId":9,"pinIndex":0},"input":{"nodeId":2,"pinIndex":0}}
    ]
})";

TEST(EffectGraph, LoadsProjectIdsAndConvertsParametersWithoutDevice) {
    EffectGraph graph;
    std::istringstream input(project);
    std::string error;
    ASSERT_TRUE(graph.loadFromJson(input, &error)) << error;
    ASSERT_EQ(graph.nodes().size(),4u);
    EXPECT_EQ(graph.nodes()[2].position.x,5);
    auto exposure = toOperator(graph.nodes()[2]);
    EXPECT_EQ(exposure.id,"color.exposure");
    EXPECT_DOUBLE_EQ(std::get<double>(exposure.parameters.at("ev")),1.25);
    auto blur = toOperator(graph.nodes()[3]);
    EXPECT_EQ(blur.id,"filter.gaussian_blur");
    EXPECT_EQ(std::get<int64_t>(blur.parameters.at("radius")),3);
    EXPECT_EQ(std::get<double>(blur.parameters.at("sigma")),0);
    EXPECT_EQ(graph.addNode("grade_saturation_acescct"),10u);
}

TEST(EffectGraph, V1CompatibilityIgnoresExtraAndPrivateFields) {
    std::string file(project);
    file.replace(file.find("\"blurRadius\":3"),14,R"("blurRadius":3,"directionX":99,"future":false)");
    std::istringstream input(file);
    EffectGraph graph;
    std::string error;
    ASSERT_TRUE(graph.loadFromJson(input,&error)) << error;
    EXPECT_TRUE(graph.projectV1());
    ASSERT_TRUE(graph.node(9));
    EXPECT_FALSE(graph.node(9)->parameter.contains("future"));
    EXPECT_FALSE(graph.node(9)->parameter.contains("directionX"));
    EXPECT_TRUE(graph.updateParameter(9,{{"unknown",false}}));
    EXPECT_FALSE(graph.setEnabled(1,false));
    EXPECT_FALSE(graph.setVisible(2,false));
    EXPECT_TRUE(graph.setEnabled(7,false));
    EXPECT_TRUE(graph.setVisible(7,false));
    EXPECT_TRUE(graph.setEnabled(7,true));
    EXPECT_FALSE(graph.node(7)->active());
    EXPECT_TRUE(graph.setVisible(7,true));
    EXPECT_TRUE(graph.node(7)->active());
    auto copy = graph;
    copy.clearLines();
    EXPECT_TRUE(copy.edges().empty());
    EXPECT_EQ(copy.nodes().size(),4);
    copy.clear();
    EXPECT_TRUE(copy.nodes().empty());
    EXPECT_TRUE(graph.validate());
}

TEST(EffectGraph, InvalidLoadPreservesExistingDocument) {
    auto graph = EffectGraph::passthrough();
    for (auto replacement : {"3.5","33","1e999","false"}) {
        std::string file(project);
        file.replace(file.find(":3}"),2,std::string(":") + replacement);
        std::istringstream input(file);
        std::string error;
        EXPECT_FALSE(graph.loadFromJson(input,&error));
        EXPECT_FALSE(error.empty());
        EXPECT_TRUE(graph.validate());
        EXPECT_EQ(graph.nodes().size(),2u);
    }
}

TEST(EffectGraph, EditingRejectsCyclesDuplicatePortsAndInvalidPatches) {
    auto graph = EffectGraph::emptyStage();
    auto blur = graph.addNode("grade_gaussian_blur_acescg",{{"blurRadius",int32_t(2)}});
    auto exposure = graph.addNode("grade_exposure_acescg");
    ASSERT_TRUE(graph.connect({blur,0},{exposure,0}));
    EXPECT_FALSE(graph.connect({exposure,0},{blur,0}));
    ASSERT_TRUE(graph.connect({1,0},{blur,0}));
    EXPECT_FALSE(graph.connect({1,0},{exposure,0}));
    ASSERT_TRUE(graph.connect({exposure,0},{2,0}));
    EXPECT_TRUE(graph.moveNode(blur,{12,13}));
    EXPECT_FALSE(graph.updateParameter(blur,{{"blurRadius",3.5f}}));
    EXPECT_FALSE(graph.updateParameter(blur,{{"missing",1.0f}}));
    ASSERT_TRUE(graph.updateParameter(blur,{{"sigma",1.25f}}));
    EXPECT_EQ(std::get<int32_t>(graph.nodes()[2].parameter.at("blurRadius")),2);
    EXPECT_TRUE(graph.validate());
    EXPECT_FALSE(graph.removeNode(1));
    EXPECT_TRUE(graph.removeNode(blur));
    EXPECT_FALSE(graph.validate());
    EXPECT_TRUE(graph.connect({1,0},{exposure,0}));
    EXPECT_TRUE(graph.validate());
}

} // namespace
} // namespace heisenberg::effects
