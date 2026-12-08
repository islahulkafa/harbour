#pragma once

#include <yoga/Yoga.h>

#include <memory>
#include <vector>

namespace harbour {

struct UiRect {
    float x{0.0F};
    float y{0.0F};
    float w{0.0F};
    float h{0.0F};

    [[nodiscard]] constexpr bool Contains(float px, float py) const noexcept {
        return px >= x && px <= (x + w) && py >= y && py <= (y + h);
    }
};

class YogaNode {
public:
    YogaNode();
    ~YogaNode() noexcept;

    YogaNode(const YogaNode&) = delete;
    YogaNode& operator=(const YogaNode&) = delete;
    YogaNode(YogaNode&& other) noexcept;
    YogaNode& operator=(YogaNode&& other) noexcept;

    YogaNode* AddChild(std::unique_ptr<YogaNode> child);
    void ClearChildren();

    void SetFlexDirection(YGFlexDirection dir) noexcept;
    void SetJustifyContent(YGJustify justify) noexcept;
    void SetAlignItems(YGAlign align) noexcept;
    void SetWidth(float width) noexcept;
    void SetHeight(float height) noexcept;
    void SetMinWidth(float width) noexcept;
    void SetMinHeight(float height) noexcept;
    void SetFlexGrow(float grow) noexcept;
    void SetFlexShrink(float shrink) noexcept;
    void SetPadding(YGEdge edge, float val) noexcept;
    void SetMargin(YGEdge edge, float val) noexcept;
    void SetGap(YGGutter gutter, float val) noexcept;
    void SetDisplay(YGDisplay display) noexcept;

    void Calculate(float available_width, float available_height) noexcept;

    [[nodiscard]] UiRect LocalRect() const noexcept;
    [[nodiscard]] UiRect AbsoluteRect() const noexcept;

private:
    void UpdateAbsoluteRects(float parent_x, float parent_y) noexcept;

    YGNodeRef node_{nullptr};
    std::vector<std::unique_ptr<YogaNode>> children_;
    UiRect abs_rect_{};
};

} // namespace harbour
