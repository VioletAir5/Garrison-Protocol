#pragma once
#include "app/ViewBuilder.hpp"

namespace app
{
enum class Audience
{
    Public,
    Private,
    Both
};
[[nodiscard]] ViewFrames garrisonViews(
    const room::Room& room,
    const session::PlayerSession& viewer,
    Audience audience
);
} // namespace app
