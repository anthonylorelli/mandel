#pragma once

#include "FractalCatalog.h"
#include "HighPrecision.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>

namespace Mandelbrot
{
    enum class NavigationCommitKind
    {
        Discrete,      // Pan release, double-click, bookmark, fractal change, reset, import, zoom-anim stop
        CoalescedZoom  // Rapid wheel scroll or +/- zoom button bursts within the coalescing window
    };

    struct NavigationSnapshot
    {
        FractalType fractalType{ FractalType::Mandelbrot };
        BigFloat centerX{ -0.75 };
        BigFloat centerY{ 0.0 };
        double zoom{ 1.0 };

        bool juliaVisible{ false };
        BigFloat juliaX{ -0.75 };
        BigFloat juliaY{ 0.0 };
        BigFloat juliaCenterX{ 0.0 };
        BigFloat juliaCenterY{ 0.0 };
        double juliaZoom{ 1.0 };

        static bool NearlyEqualZoom(double a, double b) noexcept
        {
            if (!std::isfinite(a) || !std::isfinite(b)) return false;
            const double scale = std::max({ 1.0, std::abs(a), std::abs(b) });
            return std::abs(a - b) <= 1e-12 * scale;
        }

        static bool NearlyEqualCoord(const BigFloat& a, const BigFloat& b, double zoomScale) noexcept
        {
            if (a == b) return true;
            if (!std::isfinite(zoomScale) || !(zoomScale > 0.0)) return false;
            // Multiply difference by zoom in BigFloat so sub-pixel checks remain accurate up to 1e300.
            const double scaledDiff = ((a - b).Abs() * BigFloat(zoomScale)).ToDouble();
            return std::isfinite(scaledDiff) && scaledDiff <= 1e-9;
        }

        bool IsEquivalentTo(const NavigationSnapshot& other) const noexcept
        {
            if (fractalType != other.fractalType || juliaVisible != other.juliaVisible)
            {
                return false;
            }
            if (!NearlyEqualZoom(zoom, other.zoom))
            {
                return false;
            }
            const double mainScale = std::max(zoom, other.zoom);
            if (!NearlyEqualCoord(centerX, other.centerX, mainScale) ||
                !NearlyEqualCoord(centerY, other.centerY, mainScale))
            {
                return false;
            }
            if (juliaVisible)
            {
                if (!NearlyEqualZoom(juliaZoom, other.juliaZoom))
                {
                    return false;
                }
                const double jScale = std::max(juliaZoom, other.juliaZoom);
                if (!NearlyEqualCoord(juliaX, other.juliaX, std::max(1.0, mainScale)) ||
                    !NearlyEqualCoord(juliaY, other.juliaY, std::max(1.0, mainScale)) ||
                    !NearlyEqualCoord(juliaCenterX, other.juliaCenterX, jScale) ||
                    !NearlyEqualCoord(juliaCenterY, other.juliaCenterY, jScale))
                {
                    return false;
                }
            }
            return true;
        }
    };

    // Bounded viewport navigation history supporting Back/Forward traversal and
    // time-window coalescing for continuous wheel/button zoom bursts.
    class NavigationHistory
    {
    public:
        static constexpr size_t kDefaultMaxEntries = 100;
        static constexpr int64_t kDefaultCoalesceWindowMs = 750;

        explicit NavigationHistory(
            size_t maxEntries = kDefaultMaxEntries,
            int64_t coalesceWindowMs = kDefaultCoalesceWindowMs) noexcept
            : m_maxEntries(std::max<size_t>(2, maxEntries))
            , m_coalesceWindowMs(std::max<int64_t>(0, coalesceWindowMs))
        {
        }

        void Clear() noexcept
        {
            m_entries.clear();
            m_cursor = 0;
            m_lastWasCoalescedZoom = false;
            m_lastCommitMs = 0;
        }

        void Reset(const NavigationSnapshot& initial)
        {
            Clear();
            m_entries.push_back(initial);
            m_cursor = 0;
        }

        // Records a visited viewport snapshot. Returns true if the stack changed.
        bool Record(
            const NavigationSnapshot& snapshot,
            NavigationCommitKind kind,
            int64_t timestampMs)
        {
            if (m_entries.empty())
            {
                m_entries.push_back(snapshot);
                m_cursor = 0;
                m_lastWasCoalescedZoom = (kind == NavigationCommitKind::CoalescedZoom);
                m_lastCommitMs = timestampMs;
                return true;
            }

            if (snapshot.IsEquivalentTo(m_entries[m_cursor]))
            {
                if (kind == NavigationCommitKind::Discrete)
                {
                    m_lastWasCoalescedZoom = false;
                }
                return false;
            }

            const bool atTip = (m_cursor + 1 == m_entries.size());
            const int64_t dt = timestampMs - m_lastCommitMs;
            const bool withinWindow = (dt >= 0) && (dt <= m_coalesceWindowMs);
            const auto& cur = m_entries[m_cursor];
            const bool canCoalesce =
                kind == NavigationCommitKind::CoalescedZoom &&
                m_lastWasCoalescedZoom &&
                atTip &&
                m_cursor > 0 &&
                withinWindow &&
                cur.fractalType == snapshot.fractalType &&
                cur.juliaVisible == snapshot.juliaVisible;

            if (canCoalesce)
            {
                if (snapshot.IsEquivalentTo(m_entries[m_cursor - 1]))
                {
                    m_entries.pop_back();
                    --m_cursor;
                    m_lastWasCoalescedZoom = false;
                    return true;
                }
                m_entries[m_cursor] = snapshot;
                m_lastCommitMs = timestampMs;
                return true;
            }

            // Truncate any forward branch before appending the new destination.
            if (!atTip)
            {
                m_entries.erase(
                    m_entries.begin() + static_cast<std::ptrdiff_t>(m_cursor + 1),
                    m_entries.end());
            }

            m_entries.push_back(snapshot);
            m_cursor = m_entries.size() - 1;

            while (m_entries.size() > m_maxEntries)
            {
                m_entries.pop_front();
                if (m_cursor > 0) --m_cursor;
            }

            m_lastWasCoalescedZoom = (kind == NavigationCommitKind::CoalescedZoom);
            m_lastCommitMs = timestampMs;
            return true;
        }

        bool CanGoBack() const noexcept
        {
            return !m_entries.empty() && m_cursor > 0;
        }

        bool CanGoForward() const noexcept
        {
            return !m_entries.empty() && (m_cursor + 1) < m_entries.size();
        }

        std::optional<NavigationSnapshot> GoBack()
        {
            if (!CanGoBack()) return std::nullopt;
            --m_cursor;
            m_lastWasCoalescedZoom = false;
            return m_entries[m_cursor];
        }

        std::optional<NavigationSnapshot> GoForward()
        {
            if (!CanGoForward()) return std::nullopt;
            ++m_cursor;
            m_lastWasCoalescedZoom = false;
            return m_entries[m_cursor];
        }

        const NavigationSnapshot* Current() const noexcept
        {
            if (m_entries.empty()) return nullptr;
            return &m_entries[m_cursor];
        }

        size_t Size() const noexcept { return m_entries.size(); }
        size_t CurrentIndex() const noexcept { return m_cursor; }
        size_t BackCount() const noexcept { return m_entries.empty() ? 0 : m_cursor; }
        size_t ForwardCount() const noexcept { return m_entries.empty() ? 0 : (m_entries.size() - 1 - m_cursor); }

    private:
        std::deque<NavigationSnapshot> m_entries;
        size_t m_cursor{ 0 };
        size_t m_maxEntries{ kDefaultMaxEntries };
        int64_t m_coalesceWindowMs{ kDefaultCoalesceWindowMs };
        bool m_lastWasCoalescedZoom{ false };
        int64_t m_lastCommitMs{ 0 };
    };
}
