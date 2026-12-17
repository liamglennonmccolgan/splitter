#include "splitter/nav/GridNav.hpp"

#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/physics/Physics2D.hpp"
#include "splitter/render/Components.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>
#include <unordered_set>

namespace splitter {

void registerGridNavComponents(ComponentRegistry& registry) {
    registry.add<NavAgent2D>("NavAgent2D")
        .field("speed", &NavAgent2D::speed)
        .field("diagonal", &NavAgent2D::diagonal)
        .field("stoppingDistance", &NavAgent2D::stoppingDistance)
        .field("destination", &NavAgent2D::destination)
        .field("moving", &NavAgent2D::moving)
        .field("state", &NavAgent2D::state)
        .field("velocity", &NavAgent2D::velocity);
}

namespace {

constexpr float kDiagonalCost = 1.41421356f;

/// A tilemap seen as a grid of open and blocked cells.
class Grid {
public:
    Grid(const Tilemap& map, Vec2 origin) : m_map(map), m_origin(origin) {
        m_rows = static_cast<int>(map.rows.size());
        for (const std::string& row : map.rows) {
            m_columns = std::max(m_columns, static_cast<int>(row.size()));
        }
        m_tile = map.tileSize > 0.0f ? map.tileSize : 1.0f;
    }

    [[nodiscard]] int columns() const { return m_columns; }
    [[nodiscard]] int rows() const { return m_rows; }

    [[nodiscard]] bool inside(int c, int r) const {
        return c >= 0 && r >= 0 && c < m_columns && r < m_rows;
    }

    [[nodiscard]] bool open(int c, int r) const {
        if (!inside(c, r)) {
            return false;
        }
        const std::string& line = m_map.rows[static_cast<std::size_t>(r)];
        if (c >= static_cast<int>(line.size())) {
            return true;
        }
        return m_map.solid.find(line[static_cast<std::size_t>(c)]) == std::string::npos;
    }

    [[nodiscard]] int column(float x) const {
        return static_cast<int>(std::floor((x - m_origin.x) / m_tile));
    }
    [[nodiscard]] int row(float y) const {
        return static_cast<int>(std::floor((m_origin.y - y) / m_tile));
    }
    [[nodiscard]] bool openAt(Vec2 p) const { return open(column(p.x), row(p.y)); }

    [[nodiscard]] Vec2 center(int c, int r) const {
        return {m_origin.x + (static_cast<float>(c) + 0.5f) * m_tile,
                m_origin.y - (static_cast<float>(r) + 0.5f) * m_tile};
    }

    [[nodiscard]] bool containsPoint(Vec2 p) const { return inside(column(p.x), row(p.y)); }

    /// True if a body about 0.6 tiles wide can slide from `a` to `b` without touching a solid tile.
    [[nodiscard]] bool clearLine(Vec2 a, Vec2 b) const {
        const Vec2 d = b - a;
        const float length = std::sqrt(d.x * d.x + d.y * d.y);
        const int steps = std::max(1, static_cast<int>(std::ceil(length / (m_tile * 0.2f))));
        const float half = m_tile * 0.3f;
        const int ac = column(a.x);
        const int ar = row(a.y);
        const int bc = column(b.x);
        const int br = row(b.y);
        for (int i = 0; i <= steps; ++i) {
            const Vec2 p = a + d * (static_cast<float>(i) / static_cast<float>(steps));
            if (!openAt(p)) {
                return false;
            }
            // Brushing a wall is fine inside the end cells: the walker is there anyway.
            const int c = column(p.x);
            const int r = row(p.y);
            if ((c == ac && r == ar) || (c == bc && r == br)) {
                continue;
            }
            if (!openAt({p.x - half, p.y - half}) || !openAt({p.x + half, p.y - half}) ||
                !openAt({p.x - half, p.y + half}) || !openAt({p.x + half, p.y + half})) {
                return false;
            }
        }
        return true;
    }

private:
    const Tilemap& m_map;
    Vec2 m_origin;
    int m_columns = 0;
    int m_rows = 0;
    float m_tile = 1.0f;
};

/// Nearest open cell to (c, r) by breadth-first search, or -1.
int nearestOpen(const Grid& grid, int c, int r, int maxRadius) {
    for (int radius = 1; radius <= maxRadius; ++radius) {
        int best = -1;
        float bestDistance = std::numeric_limits<float>::max();
        for (int dr = -radius; dr <= radius; ++dr) {
            for (int dc = -radius; dc <= radius; ++dc) {
                if (std::max(std::abs(dc), std::abs(dr)) != radius || !grid.open(c + dc, r + dr)) {
                    continue;
                }
                const auto d = static_cast<float>(dc * dc + dr * dr);
                if (d < bestDistance) {
                    bestDistance = d;
                    best = (r + dr) * grid.columns() + (c + dc);
                }
            }
        }
        if (best >= 0) {
            return best;
        }
    }
    return -1;
}

} // namespace

std::optional<std::vector<Vec2>> findGridPath(const Tilemap& map, Vec2 mapOrigin, Vec2 from,
                                              Vec2 to, bool diagonal, bool* reachedGoal) {
    const Grid grid(map, mapOrigin);
    const int columns = grid.columns();
    if (columns == 0 || grid.rows() == 0) {
        return std::nullopt;
    }
    int startC = grid.column(from.x);
    int startR = grid.row(from.y);
    if (!grid.inside(startC, startR)) {
        return std::nullopt;
    }
    if (!grid.open(startC, startR)) {
        // Standing in a wall (pushed there, or spawned badly): start from the nearest open cell.
        const int cell = nearestOpen(grid, startC, startR, 2);
        if (cell < 0) {
            return std::nullopt;
        }
        startC = cell % columns;
        startR = cell / columns;
    }
    const int goalC = std::clamp(grid.column(to.x), 0, columns - 1);
    const int goalR = std::clamp(grid.row(to.y), 0, grid.rows() - 1);
    const bool goalOnMap = grid.containsPoint(to) && grid.open(goalC, goalR);

    const auto cellCount = static_cast<std::size_t>(columns * grid.rows());
    std::vector<float> cost(cellCount, std::numeric_limits<float>::max());
    std::vector<int> parent(cellCount, -1);
    std::vector<bool> closed(cellCount, false);
    auto heuristic = [&](int c, int r) {
        const auto dc = static_cast<float>(std::abs(c - goalC));
        const auto dr = static_cast<float>(std::abs(r - goalR));
        return diagonal ? std::max(dc, dr) + (kDiagonalCost - 1.0f) * std::min(dc, dr) : dc + dr;
    };
    using Node = std::pair<float, int>; // estimated total cost, cell
    std::priority_queue<Node, std::vector<Node>, std::greater<>> open;
    const int start = startR * columns + startC;
    const int goal = goalR * columns + goalC;
    cost[static_cast<std::size_t>(start)] = 0.0f;
    open.emplace(heuristic(startC, startR), start);
    int closest = start;
    float closestH = heuristic(startC, startR);
    bool found = false;
    while (!open.empty()) {
        const int cell = open.top().second;
        open.pop();
        if (closed[static_cast<std::size_t>(cell)]) {
            continue;
        }
        closed[static_cast<std::size_t>(cell)] = true;
        const int c = cell % columns;
        const int r = cell / columns;
        const float h = heuristic(c, r);
        if (h < closestH) {
            closestH = h;
            closest = cell;
        }
        if (cell == goal && goalOnMap) {
            found = true;
            break;
        }
        for (int dr = -1; dr <= 1; ++dr) {
            for (int dc = -1; dc <= 1; ++dc) {
                if ((dc == 0 && dr == 0) || (!diagonal && dc != 0 && dr != 0)) {
                    continue;
                }
                const int nc = c + dc;
                const int nr = r + dr;
                if (!grid.open(nc, nr)) {
                    continue;
                }
                // No squeezing diagonally between two solid tiles or across a corner.
                if (dc != 0 && dr != 0 && (!grid.open(c + dc, r) || !grid.open(c, r + dr))) {
                    continue;
                }
                const int next = nr * columns + nc;
                const float step = (dc != 0 && dr != 0) ? kDiagonalCost : 1.0f;
                const float newCost = cost[static_cast<std::size_t>(cell)] + step;
                if (newCost < cost[static_cast<std::size_t>(next)]) {
                    cost[static_cast<std::size_t>(next)] = newCost;
                    parent[static_cast<std::size_t>(next)] = cell;
                    open.emplace(newCost + heuristic(nc, nr), next);
                }
            }
        }
    }
    const int end = found ? goal : closest;
    std::vector<int> cells;
    for (int cell = end; cell >= 0; cell = parent[static_cast<std::size_t>(cell)]) {
        cells.push_back(cell);
    }
    std::reverse(cells.begin(), cells.end());

    // Through cell centers, then keep only the corners a straight walk needs.
    std::vector<Vec2> raw;
    raw.push_back(from);
    for (std::size_t i = 1; i + 1 < cells.size(); ++i) {
        raw.push_back(grid.center(cells[i] % columns, cells[i] / columns));
    }
    raw.push_back(found ? to : grid.center(end % columns, end / columns));
    std::vector<Vec2> path{raw.front()};
    std::size_t anchor = 0;
    while (anchor + 1 < raw.size()) {
        std::size_t next = anchor + 1;
        while (next + 1 < raw.size() && grid.clearLine(raw[anchor], raw[next + 1])) {
            ++next;
        }
        path.push_back(raw[next]);
        anchor = next;
    }
    if (reachedGoal != nullptr) {
        *reachedGoal = found;
    }
    return path;
}

std::optional<std::vector<Vec2>> GridNav::findPath(World& world, Vec2 from, Vec2 to, bool diagonal,
                                                   bool* reachedGoal) {
    std::optional<std::vector<Vec2>> result;
    world.each<Tilemap, Transform2D>([&](Entity, Tilemap& map, Transform2D& t) {
        if (result || map.solid.empty()) {
            return;
        }
        const Grid grid(map, t.position);
        if (grid.containsPoint(from)) {
            result = findGridPath(map, t.position, from, to, diagonal, reachedGoal);
        }
    });
    return result;
}

void GridNav::step(World& world, float dt) {
    std::unordered_set<std::uint64_t> seen;
    world.each<NavAgent2D, Transform2D>([&](Entity e, NavAgent2D& a, Transform2D& t) {
        seen.insert(e.toBits());
        AgentPath& path = m_paths[e.toBits()];
        RigidBody2D* body = world.get<RigidBody2D>(e);
        if (body != nullptr && body->motion != "dynamic") {
            body = nullptr;
        }
        auto stop = [&] {
            a.velocity = {};
            if (body != nullptr) {
                body->velocity = {};
            }
        };

        if (a.moving && (!path.active || !(a.destination == path.destination))) {
            bool reached = false;
            auto points = findPath(world, t.position, a.destination, a.diagonal, &reached);
            path.destination = a.destination;
            if (!points || points->size() < 2) {
                path.active = false;
                a.moving = false;
                a.state = points ? (reached ? "arrived" : "unreachable") : "unreachable";
                stop();
                return;
            }
            path.points = std::move(*points);
            path.next = 1;
            path.reachesGoal = reached;
            path.active = true;
            a.state = "moving";
        } else if (!a.moving && path.active) {
            path.active = false;
            if (a.state == "moving") {
                a.state = "idle";
            }
            stop();
            return;
        }
        if (!path.active) {
            return;
        }

        const float stopDistance = std::max(a.stoppingDistance, 0.01f);
        float budget = a.speed * dt;
        Vec2 position = t.position;
        Vec2 heading;
        while (path.next < path.points.size()) {
            const Vec2 target = path.points[path.next];
            const Vec2 d = target - position;
            const float distance = std::sqrt(d.x * d.x + d.y * d.y);
            const bool last = path.next + 1 == path.points.size();
            if (distance > 1e-5f) {
                heading = d * (1.0f / distance);
            }
            if (body != nullptr) {
                // A body cannot be teleported along the path: steer it, and let physics move it.
                if (distance <= (last ? stopDistance : std::max(stopDistance, 0.15f))) {
                    ++path.next;
                    continue;
                }
                const float speed = std::min(a.speed, distance / std::max(dt, 1e-4f));
                body->velocity = heading * speed;
                a.velocity = body->velocity;
                return;
            }
            if (distance <= budget) {
                position = target;
                budget -= distance;
                ++path.next;
                continue;
            }
            position += heading * budget;
            budget = 0.0f;
            break;
        }
        if (body == nullptr) {
            a.velocity = (position - t.position) * (1.0f / std::max(dt, 1e-4f));
            t.position = position;
        }
        if (path.next >= path.points.size()) {
            path.active = false;
            a.moving = false;
            a.state = path.reachesGoal ? "arrived" : "unreachable";
            stop();
        }
    });
    std::erase_if(m_paths, [&](const auto& entry) { return !seen.contains(entry.first); });
}

} // namespace splitter
