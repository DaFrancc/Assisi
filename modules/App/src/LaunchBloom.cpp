/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include <Assisi/App/LaunchBloom.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace Assisi::App
{
namespace
{

constexpr std::size_t kPetals = 12;

/// A petal is a circle. Full grown, its middle is this far from the window's
/// and it is this large, in distances from the middle to a corner. Larger than
/// it is far, each reaches past the middle; and twelve side by side meet beyond
/// the corners, so together they leave nothing uncovered.
constexpr double kPetalDistance = 0.55;
constexpr double kPetalRadius = 0.62;

/// How large the flower is once every petal has opened, before it swells.
constexpr double kFlowerSize = 0.3;

/// When the first petal starts to open and to swell, how much later each next
/// one does, and how long one takes. All are shares of the way to covering the
/// window.
constexpr double kOpenStart = 0.06;
constexpr double kOpenStagger = 0.035;
constexpr double kOpenLength = 0.17;
constexpr double kSwellStart = 0.56;
constexpr double kSwellStagger = 0.012;
constexpr double kSwellLength = 1.0 - kSwellStart - (kSwellStagger * static_cast<double>(kPetals - 1));

/// How far past its size a petal springs as it opens.
constexpr double kSpring = 1.4;

/// How long a petal that has covered its part of the window goes on growing
/// before it slows down, in times it took to swell.
constexpr double kDrift = 0.35;

/// How far the flower turns while it grows, and where its first petal points:
/// straight up.
constexpr double kTurn = std::numbers::pi / 5.0;
constexpr double kFirstPetal = -std::numbers::pi / 2.0;

/// The edge's width, in distances from the middle to a corner, and in pixels at
/// the least.
constexpr double kEdgeShare = 0.0022;
constexpr double kThinnestEdge = 2.0;

/// How strongly the edges inside the flower show next to the one around it.
constexpr double kInnerEdgeOpacity = 0.55;
constexpr double kLinesFadeStart = 1.15;

constexpr double kBreathLength = 0.12;
constexpr double kBreathDepth = 0.06;

constexpr double kCardFadeStart = 0.66;
constexpr double kCardFadeEnd = 0.86;

/// How far @p progress is through what starts at @p start and takes @p length.
double Share(double progress, double start, double length)
{
    return std::clamp((progress - start) / length, 0.0, 1.0);
}

double EaseInOut(double t)
{
    return t * t * (3.0 - (2.0 * t));
}

/// Reaches 1 fast, goes past it and comes back.
double SpringOut(double t)
{
    const double left = t - 1.0;
    return 1.0 + (left * left * (((kSpring + 1.0) * left) + kSpring));
}

/// Gathers speed until 1, then goes on past it ever more slowly, so that a petal
/// never stops as it reaches its place.
double Swell(double t)
{
    if (t <= 1.0)
    {
        const double started = std::max(t, 0.0);
        return started * started;
    }
    return 1.0 + (2.0 * kDrift * (1.0 - std::exp((1.0 - t) / kDrift)));
}

struct Petal
{
    double x = 0.0;
    double y = 0.0;
    double radius = 0.0;
};

/// The flower's petals at @p progress, those not open yet having no size.
std::array<Petal, kPetals> PetalsAt(Mondrian::Extent window, double progress)
{
    const double middleX = static_cast<double>(window.width) / 2.0;
    const double middleY = static_cast<double>(window.height) / 2.0;
    const double corner = std::hypot(middleX, middleY);

    std::array<Petal, kPetals> petals;
    for (std::size_t i = 0; i < kPetals; ++i)
    {
        const double order = static_cast<double>(i);
        const double open = SpringOut(Share(progress, kOpenStart + (kOpenStagger * order), kOpenLength));
        const double swell = Swell((progress - kSwellStart - (kSwellStagger * order)) / kSwellLength);
        const double size = corner * ((kFlowerSize * open) + ((1.0 - kFlowerSize) * swell));
        const double angle = kFirstPetal + (kTurn * EaseInOut(Share(progress, 0.0, kBloomEnd))) +
                             (2.0 * std::numbers::pi * order / static_cast<double>(kPetals));
        petals[i] = Petal{.x = middleX + (std::cos(angle) * kPetalDistance * size),
                          .y = middleY + (std::sin(angle) * kPetalDistance * size),
                          .radius = kPetalRadius * size};
    }
    return petals;
}

double EdgeWidth(Mondrian::Extent window)
{
    const double corner = std::hypot(static_cast<double>(window.width), static_cast<double>(window.height)) / 2.0;
    return std::max(corner * kEdgeShare, kThinnestEdge);
}

/// Adds the circle of @p petal made @p grown pixels larger all around.
Mondrian::QuadBuilder Circle(Mondrian::DrawList &list, const Petal &petal, double grown)
{
    const double radius = petal.radius <= 0.0 ? 0.0 : petal.radius + grown;
    Mondrian::QuadBuilder quad = list.Quad(Mondrian::Rect{.x = static_cast<float>(petal.x - radius),
                                                          .y = static_cast<float>(petal.y - radius),
                                                          .width = static_cast<float>(2.0 * radius),
                                                          .height = static_cast<float>(2.0 * radius)});
    quad.Corners(static_cast<float>(radius), Mondrian::CornerStyle::Rounded);
    return quad;
}

} // namespace

void DrawPetals(Mondrian::DrawList &list, Mondrian::Extent window, const BloomColors &colors, double progress)
{
    const std::array<Petal, kPetals> petals = PetalsAt(window, progress);
    const double edge = EdgeWidth(window);

    // Every edge goes under every petal, so what is left of them is one line
    // around the whole flower.
    for (const Petal &petal : petals)
    {
        Circle(list, petal, edge).Fill(colors.edge);
    }
    for (const Petal &petal : petals)
    {
        Circle(list, petal, 0.0).Fill(colors.petal);
    }
}

void DrawPetalLines(Mondrian::DrawList &list, Mondrian::Extent window, const BloomColors &colors, double progress)
{
    Math::Color4<Math::ColorSpace::Srgb> inner = colors.edge;
    inner.a *= static_cast<float>(kInnerEdgeOpacity * 
                                  (1.0 - EaseInOut(Share(progress, kLinesFadeStart, kBloomEnd - kLinesFadeStart))));
    Math::Color4<Math::ColorSpace::Srgb> clear = colors.petal;
    clear.a = 0.f;
    for (const Petal &petal : PetalsAt(window, progress))
    {
        Circle(list, petal, 0.0).Fill(clear).Border(static_cast<float>(EdgeWidth(window)), inner);
    }
}

float BloomCardScale(double progress)
{
    const double breath = std::sin(std::numbers::pi * Share(progress, 0.0, kBreathLength));
    return static_cast<float>(1.0 - (kBreathDepth * breath));
}

float BloomCardOpacity(double progress)
{
    return static_cast<float>(1.0 - EaseInOut(Share(progress, kCardFadeStart, kCardFadeEnd - kCardFadeStart)));
}

} // namespace Assisi::App
