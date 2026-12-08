#include "ui/layout/yoga_node.hpp"

#include <utility>

namespace harbour {

YogaNode::YogaNode() : node_(YGNodeNew()) {}

YogaNode::~YogaNode() noexcept {
    children_.clear();
    if (node_ != nullptr) {
        YGNodeFree(node_);
        node_ = nullptr;
    }
}

YogaNode::YogaNode(YogaNode&& other) noexcept
    : node_(std::exchange(other.node_, nullptr)), children_(std::move(other.children_)),
      abs_rect_(other.abs_rect_) {}

YogaNode& YogaNode::operator=(YogaNode&& other) noexcept {
    if (this != &other) {
        children_.clear();
        if (node_ != nullptr) {
            YGNodeFree(node_);
        }
        node_ = std::exchange(other.node_, nullptr);
        children_ = std::move(other.children_);
        abs_rect_ = other.abs_rect_;
    }
    return *this;
}

YogaNode* YogaNode::AddChild(std::unique_ptr<YogaNode> child) {
    const std::size_t idx = children_.size();
    YGNodeInsertChild(node_, child->node_, idx);
    children_.push_back(std::move(child));
    return children_.back().get();
}

void YogaNode::ClearChildren() {
    YGNodeRemoveAllChildren(node_);
    children_.clear();
}

void YogaNode::SetFlexDirection(YGFlexDirection dir) noexcept {
    YGNodeStyleSetFlexDirection(node_, dir);
}
void YogaNode::SetJustifyContent(YGJustify justify) noexcept {
    YGNodeStyleSetJustifyContent(node_, justify);
}
void YogaNode::SetAlignItems(YGAlign align) noexcept { YGNodeStyleSetAlignItems(node_, align); }
void YogaNode::SetWidth(float width) noexcept { YGNodeStyleSetWidth(node_, width); }
void YogaNode::SetHeight(float height) noexcept { YGNodeStyleSetHeight(node_, height); }
void YogaNode::SetMinWidth(float width) noexcept { YGNodeStyleSetMinWidth(node_, width); }
void YogaNode::SetMinHeight(float height) noexcept { YGNodeStyleSetMinHeight(node_, height); }
void YogaNode::SetFlexGrow(float grow) noexcept { YGNodeStyleSetFlexGrow(node_, grow); }
void YogaNode::SetFlexShrink(float shrink) noexcept { YGNodeStyleSetFlexShrink(node_, shrink); }
void YogaNode::SetPadding(YGEdge edge, float val) noexcept {
    YGNodeStyleSetPadding(node_, edge, val);
}
void YogaNode::SetMargin(YGEdge edge, float val) noexcept {
    YGNodeStyleSetMargin(node_, edge, val);
}
void YogaNode::SetGap(YGGutter gutter, float val) noexcept {
    YGNodeStyleSetGap(node_, gutter, val);
}
void YogaNode::SetDisplay(YGDisplay display) noexcept { YGNodeStyleSetDisplay(node_, display); }

void YogaNode::Calculate(float available_width, float available_height) noexcept {
    YGNodeCalculateLayout(node_, available_width, available_height, YGDirectionLTR);
    UpdateAbsoluteRects(0.0F, 0.0F);
}

UiRect YogaNode::LocalRect() const noexcept {
    return UiRect{.x = YGNodeLayoutGetLeft(node_),
                  .y = YGNodeLayoutGetTop(node_),
                  .w = YGNodeLayoutGetWidth(node_),
                  .h = YGNodeLayoutGetHeight(node_)};
}

UiRect YogaNode::AbsoluteRect() const noexcept { return abs_rect_; }

void YogaNode::UpdateAbsoluteRects(float parent_x, float parent_y) noexcept {
    const UiRect loc = LocalRect();
    abs_rect_ = UiRect{parent_x + loc.x, parent_y + loc.y, loc.w, loc.h};
    for (auto& child : children_) {
        child->UpdateAbsoluteRects(abs_rect_.x, abs_rect_.y);
    }
}

} // namespace harbour
