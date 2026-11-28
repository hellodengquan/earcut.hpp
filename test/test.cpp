#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <mapbox/earcut.hpp>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "fixtures/geometries.hpp"
#include "fixtures/mvt_fixture.hpp"

template <typename Point>
double triangleArea(const Point& a, const Point& b, const Point& c) {
    using namespace mapbox::util;
    return double(std::abs(
               (nth<0, Point>::get(a) - nth<0, Point>::get(c)) * (nth<1, Point>::get(b) - nth<1, Point>::get(a)) -
               (nth<0, Point>::get(a) - nth<0, Point>::get(b)) * (nth<1, Point>::get(c) - nth<1, Point>::get(a)))) /
           2;
}

template <typename Vertices, typename Indices>
double trianglesArea(const Vertices& vertices, const Indices& indices) {
    double area = 0;
    for (size_t i = 0; i < indices.size(); i += 3) {
        area += triangleArea(vertices[indices[i]], vertices[indices[i + 1]], vertices[indices[i + 2]]);
    }
    return area;
}

template <typename Ring>
double ringArea(const Ring& points) {
    using namespace mapbox::util;
    using Point = typename Ring::value_type;
    double sum = 0;
    for (size_t i = 0, len = points.size(), j = len - 1; i < len; j = i++) {
        sum += (nth<0, Point>::get(points[i]) - nth<0, Point>::get(points[j])) *
               (nth<1, Point>::get(points[i]) + nth<1, Point>::get(points[j]));
    }
    return std::abs(sum) / 2;
}

template <typename Polygon>
double polygonArea(const Polygon& rings) {
    if (rings.empty()) return .0;
    double sum = ringArea(rings[0]);
    for (size_t i = 1; i < rings.size(); i++) {
        sum -= ringArea(rings[i]);
    }
    return std::max(sum, .0);
}

std::string formatPercent(double num) {
    std::stringstream ss;
    ss.imbue(std::locale(""));
    ss << std::fixed << std::setprecision(6) << num * 100 << "%";
    return ss.str();
}

class EarcutAreaTest : public ::testing::TestWithParam<mapbox::fixtures::FixtureTester*> {};

TEST_P(EarcutAreaTest, EarcutTriangulation) {
    auto fixture = GetParam();

    const auto expectedArea = polygonArea(fixture->polygon());
    const auto expectedTriangles = fixture->expectedTriangles;

    const auto earcut = fixture->earcut();
    const auto earcutTriangles = earcut.indices.size() / 3;

    EXPECT_EQ(earcutTriangles, expectedTriangles)
        << fixture->name << ": " << earcutTriangles << " triangles when expected " << expectedTriangles;

    if (expectedTriangles > 0) {
        const auto area = trianglesArea(earcut.vertices, earcut.indices);
        const double deviation = (expectedArea == area) ? 0
                                 : expectedArea == 0    ? std::numeric_limits<double>::infinity()
                                                        : std::abs(area - expectedArea) / expectedArea;

        EXPECT_LE(deviation, fixture->expectedEarcutDeviation)
            << fixture->name << ": earcut deviation " << formatPercent(deviation) << " is not less than "
            << formatPercent(fixture->expectedEarcutDeviation);
    }
}

TEST(EarcutBasicTest, EmptyInput) {
    auto polygon = mapbox::fixtures::Polygon<std::pair<int, int>>{};
    EarcutTesselator<int, decltype(polygon)> tesselator(polygon);
    tesselator.run();
    EXPECT_TRUE(tesselator.indices().empty()) << "empty input should produce empty result";
}

TEST(EarcutBasicTest, CollinearPolygon) {
    // on the line y = 2x; the shoelace area isn't exactly zero, but there's nothing to triangulate
    auto polygon =
        mapbox::fixtures::Polygon<std::pair<double, double>>{{{0.1, 0.2}, {1.3, 2.6}, {2.5, 5.0}, {3.7, 7.4}}};
    EarcutTesselator<double, decltype(polygon)> tesselator(polygon);
    tesselator.run();
    EXPECT_TRUE(tesselator.indices().empty()) << "collinear polygon should produce no triangles";
}

// The old codegen picked short/int/double per fixture to exercise the templates for integer
// point types. The runtime loader uses double throughout, so cover the integer paths explicitly
// here: a square with a square hole triangulates to 8 triangles with zero area deviation.
template <typename T>
void checkSquareWithHole() {
    mapbox::fixtures::Polygon<std::pair<T, T>> polygon{
        {{0, 0}, {100, 0}, {100, 100}, {0, 100}},
        {{25, 25}, {75, 25}, {75, 75}, {25, 75}},
    };
    EarcutTesselator<T, decltype(polygon)> tesselator(polygon);
    tesselator.run();

    const auto& indices = tesselator.indices();
    EXPECT_EQ(indices.size() / 3, 8u);

    const double expectedArea = polygonArea(polygon);
    const double area = trianglesArea(tesselator.vertices(), indices);
    EXPECT_DOUBLE_EQ(area, expectedArea);
}

TEST(EarcutTypedInput, Short) {
    checkSquareWithHole<short>();
}
TEST(EarcutTypedInput, Int) {
    checkSquareWithHole<int>();
}
TEST(EarcutTypedInput, Double) {
    checkSquareWithHole<double>();
}

// A minimal container whose size() returns a *signed* type, mimicking Qt's QList (qsizetype).
// earcut is a template, so signedness warnings (-Wsign-compare / -Wsign-conversion) only fire for
// the container types it is actually instantiated with. Every other test uses std::vector, whose
// size() is unsigned, so this instantiation is what guards the signed-size container path against
// regressions like PR #119 — under the CI's -Werror build, a reintroduced mismatch fails the build.
template <typename T>
class SignedSizeList {
public:
    using value_type = T;
    using size_type = std::ptrdiff_t; // signed, like Qt's qsizetype

    SignedSizeList() = default;
    SignedSizeList(std::initializer_list<T> init) : data_(init) {}

    size_type size() const { return static_cast<size_type>(data_.size()); }
    bool empty() const { return data_.empty(); }
    const T& operator[](std::size_t i) const { return data_[i]; }

private:
    std::vector<T> data_;
};

TEST(EarcutTypedInput, SignedSizeContainer) {
    using Ring = SignedSizeList<std::pair<double, double>>;
    SignedSizeList<Ring> polygon{
        Ring{{0, 0}, {100, 0}, {100, 100}, {0, 100}},
        Ring{{25, 25}, {75, 25}, {75, 75}, {25, 75}},
    };
    const auto indices = mapbox::earcut<uint32_t>(polygon);
    EXPECT_EQ(indices.size() / 3, 8u);
}

// ---- refine() ------------------------------------------------------------------------------

template <typename Vertices, typename Indices>
double trianglePerimeter(const Vertices& verts, const Indices& indices) {
    using namespace mapbox::util;
    using Point = typename Vertices::value_type;
    double perimeter = 0;
    for (size_t i = 0; i < indices.size(); i += 3) {
        const auto& a = verts[indices[i]];
        const auto& b = verts[indices[i + 1]];
        const auto& c = verts[indices[i + 2]];
        const double ax = nth<0, Point>::get(a), ay = nth<1, Point>::get(a);
        const double bx = nth<0, Point>::get(b), by = nth<1, Point>::get(b);
        const double cx = nth<0, Point>::get(c), cy = nth<1, Point>::get(c);
        perimeter += std::hypot(ax - bx, ay - by) + std::hypot(bx - cx, by - cy) + std::hypot(cx - ax, cy - ay);
    }
    return perimeter;
}

static double refOrient(double ax, double ay, double bx, double by, double cx, double cy) {
    return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
}

// Matches detail::Refiner::inCircle (sign-negated, cocircular-tie margin) so the test agrees with
// what refine() considers legal.
static bool refInCircle(double ax, double ay, double bx, double by, double cx, double cy, double px, double py) {
    const double dx = ax - px, dy = ay - py, ex = bx - px, ey = by - py, fx = cx - px, fy = cy - py;
    const double ap = dx * dx + dy * dy, bp = ex * ex + ey * ey, cp = fx * fx + fy * fy;
    const double s = ap + bp + cp;
    return dx * (ey * cp - bp * fy) - dy * (ex * cp - bp * fx) + ap * (ex * fy - ey * fx) <= 1e-13 * s * s;
}

// Port of the JS test's countIllegalEdges: number of convex interior edges still failing inCircle.
template <typename Vertices, typename Indices>
std::size_t countIllegalEdges(const Vertices& verts, const Indices& indices) {
    using namespace mapbox::util;
    using Point = typename Vertices::value_type;
    const std::size_t n = indices.size();
    auto nextHE = [](std::size_t e) { return e - e % 3 + (e + 1) % 3; };

    std::vector<std::ptrdiff_t> halfEdges(n, -1);
    std::map<std::pair<uint32_t, uint32_t>, std::size_t> edges;
    for (std::size_t e = 0; e < n; e++) {
        const uint32_t a = uint32_t(indices[e]), b = uint32_t(indices[nextHE(e)]);
        const auto key = a < b ? std::make_pair(a, b) : std::make_pair(b, a);
        auto it = edges.find(key);
        if (it != edges.end()) {
            halfEdges[e] = std::ptrdiff_t(it->second);
            halfEdges[it->second] = std::ptrdiff_t(e);
            edges.erase(it);
        } else {
            edges.emplace(key, e);
        }
    }

    auto X = [&](std::size_t p) { return double(nth<0, Point>::get(verts[p])); };
    auto Y = [&](std::size_t p) { return double(nth<1, Point>::get(verts[p])); };

    std::size_t illegal = 0;
    for (std::size_t a = 0; a < n; a++) {
        const std::ptrdiff_t bs = halfEdges[a];
        if (bs == -1 || std::ptrdiff_t(a) > bs) continue;
        const std::size_t b = std::size_t(bs);
        const std::size_t a0 = a - a % 3, b0 = b - b % 3;
        const std::size_t ar = a0 + (a + 2) % 3, al = a0 + (a + 1) % 3, bl = b0 + (b + 2) % 3;
        const std::size_t p0 = indices[ar], pr = indices[a], pl = indices[al], p1 = indices[bl];
        const bool convex = refOrient(X(p0), Y(p0), X(pr), Y(pr), X(p1), Y(p1)) > 0 &&
                            refOrient(X(p0), Y(p0), X(p1), Y(p1), X(pl), Y(pl)) > 0;
        if (convex && !refInCircle(X(p0), Y(p0), X(pr), Y(pr), X(pl), Y(pl), X(p1), Y(p1))) illegal++;
    }
    return illegal;
}

using RefinePoint = std::pair<double, double>;

TEST(EarcutRefine, ImprovesBadQuadDiagonal) {
    std::vector<RefinePoint> verts{{0, 0}, {3, 0}, {10, 1}, {0, 2}};
    std::vector<uint32_t> triangles{2, 3, 0, 2, 0, 1};
    const double before = trianglePerimeter(verts, triangles);
    mapbox::refine(triangles, verts);
    const double after = trianglePerimeter(verts, triangles);

    EXPECT_EQ(triangles, (std::vector<uint32_t>{2, 3, 1, 3, 0, 1}));
    EXPECT_LT(after, before * 0.7);
}

TEST(EarcutRefine, LeavesGoodQuadDiagonalAlone) {
    std::vector<RefinePoint> verts{{0, 0}, {5, 0}, {4, 1}, {0, 4}};
    std::vector<uint32_t> triangles{2, 3, 0, 2, 0, 1};
    mapbox::refine(triangles, verts);
    EXPECT_EQ(triangles, (std::vector<uint32_t>{2, 3, 0, 2, 0, 1}));
}

TEST(EarcutRefine, PreservesConcavePolygon) {
    mapbox::fixtures::Polygon<RefinePoint> poly{{{0, 0}, {4, 0}, {4, 1}, {1, 1}, {1, 4}, {0, 4}}};
    std::vector<RefinePoint> verts(poly[0].begin(), poly[0].end());
    auto triangles = mapbox::earcut<uint32_t>(poly);
    const auto length = triangles.size();
    const double before = trianglePerimeter(verts, triangles);
    mapbox::refine(triangles, verts);
    const double after = trianglePerimeter(verts, triangles);

    EXPECT_EQ(triangles.size(), length);
    EXPECT_LT(after, before * 0.9);
    EXPECT_DOUBLE_EQ(trianglesArea(verts, triangles), polygonArea(poly));
}

// #205 regression: four near-cocircular points give the non-robust inCircle inconsistent signs for
// an edge and its flip; without the tie margin the Lawson cascade flips forever. Must terminate.
TEST(EarcutRefine, TerminatesOnNearCocircularPoints) {
    mapbox::fixtures::Polygon<RefinePoint> poly{{{127.65906365022843, 9.336137742499535},
                                                 {124.21725103117963, 30.888097161477972},
                                                 {91.35514946628345, 89.65621376119454},
                                                 {40.10446780041529, 121.5550560957686},
                                                 {-110.83205604043928, 64.03323632184248},
                                                 {-127.20394987965459, -14.253249980770189},
                                                 {61.074962259031416, -112.48932831632469},
                                                 {127.37846573978545, -12.598669206638515},
                                                 {127.77010311801033, -7.668164657400608}}};
    std::vector<RefinePoint> verts(poly[0].begin(), poly[0].end());
    auto triangles = mapbox::earcut<uint32_t>(poly);
    const auto length = triangles.size();
    mapbox::refine(triangles, verts);
    EXPECT_EQ(triangles.size(), length);
    const double expectedArea = polygonArea(poly);
    const double dev = std::abs(trianglesArea(verts, triangles) - expectedArea) / expectedArea;
    EXPECT_LT(dev, 1e-15);
}

TEST(EarcutRefine, LegalizesAllConvexInteriorEdgesInFixture) {
    mapbox::fixtures::FixtureTester* fixture = nullptr;
    for (auto* f : mapbox::fixtures::FixtureTester::collection())
        if (f->name == "earcut") {
            fixture = f;
            break;
        }
    ASSERT_NE(fixture, nullptr) << "earcut.json fixture not found";

    const auto& poly = fixture->polygon();
    std::vector<mapbox::fixtures::DoublePoint> verts;
    for (const auto& ring : poly)
        for (const auto& p : ring) verts.push_back(p);

    auto triangles = mapbox::earcut<uint32_t>(poly);
    mapbox::refine(triangles, verts);
    EXPECT_EQ(countIllegalEdges(verts, triangles), 0u);
    EXPECT_DOUBLE_EQ(trianglesArea(verts, triangles), polygonArea(poly));
}

// The strongest correctness gate the project has: every MVT polygon must triangulate with area
// deviation exactly 0. Integer coords make the shoelace areas exact, so anything
// above rounding noise means a dropped/duplicated triangle. Also folds in refined quality:
// after refine(), deviation stays 0, triangle count is unchanged, and the aggregate refined
// perimeter drops below 0.72x the base — the mesh got measurably better without breaking.
TEST(EarcutTiles, ZeroDeviation) {
    const auto& features = mapbox::fixtures::mvtFixture();
    EXPECT_EQ(features.size(), 119680u) << "unexpected MVT polygon count";

    std::vector<mapbox::fixtures::MvtPoint> verts;
    std::size_t failures = 0, refinedFailures = 0, lengthChanged = 0;
    double worst = 0, refinedWorst = 0;
    double basePerimeter = 0, refinedPerimeter = 0;
    for (const auto& f : features) {
        verts.clear();
        for (const auto& ring : f.polygon)
            for (const auto& p : ring) verts.push_back(p);

        auto indices = mapbox::earcut<uint32_t>(f.polygon);
        const double expectedArea = polygonArea(f.polygon);
        if (expectedArea == 0) continue;
        const double area = trianglesArea(verts, indices);
        const double deviation = std::abs(area - expectedArea) / expectedArea;
        if (deviation > 1e-9) {
            ++failures;
            worst = std::max(worst, deviation);
        }

        const auto length = indices.size();
        basePerimeter += trianglePerimeter(verts, indices);
        mapbox::refine(indices, verts);
        refinedPerimeter += trianglePerimeter(verts, indices);
        if (indices.size() != length) ++lengthChanged;

        const double refinedArea = trianglesArea(verts, indices);
        const double refinedDeviation = std::abs(refinedArea - expectedArea) / expectedArea;
        if (refinedDeviation > 1e-9) {
            ++refinedFailures;
            refinedWorst = std::max(refinedWorst, refinedDeviation);
        }
    }
    EXPECT_EQ(failures, 0u) << failures << " polygons exceed zero-deviation (worst " << formatPercent(worst) << ")";
    EXPECT_EQ(lengthChanged, 0u) << lengthChanged << " refined triangulations changed triangle count";
    EXPECT_EQ(refinedFailures, 0u) << refinedFailures << " refined polygons exceed zero-deviation (worst "
                                   << formatPercent(refinedWorst) << ")";
    EXPECT_LT(refinedPerimeter, basePerimeter * 0.72)
        << "refined perimeter ratio " << (refinedPerimeter / basePerimeter) << " not < 0.72";
}

// ---- continuous-editing integration tests -----------------------------------------------------
//
// A map editor keeps one triangulator alive and rebuilds a parcel every time a survey point is added
// or removed, or the user switches parcels (which also rebases the world origin and scale). These
// tests drive that reuse through the two things that make it tricky:
//
//   * adding/removing measurement points pushes a parcel across the 80-vertex threshold where
//     earcut switches its z-order spatial index on or off, so successive rebuilds on the same
//     instance take different code paths;
//   * switching parcels rebases the coordinate origin and scale, so state left behind by the
//     previous parcel must not leak into the next result.
//
// After every rebuild the mesh is checked against the geometry of the *current* simple polygon:
//
//   * every face index refers to the current outline only;
//   * faces form one connected component when walking from face to face across shared edges;
//   * the mesh's outer boundary lies on, and exactly covers, the parcel boundary;
//   * a long, narrow notch still opens to the outside (no face bridges it);
//   * a sparse and a densified outline may choose different diagonals, and straight-edge survey
//     points may be dropped, so equivalence is geometric — never index-for-index;
//   * a mesh that drops one face and duplicates an equal-area face elsewhere is rejected even
//     though its signed area cancels out exactly.
namespace {

using SurveyPoint = std::pair<double, double>;
using SurveyRing = std::vector<SurveyPoint>;
using SurveyPolygon = std::vector<SurveyRing>;
using SurveyIndices = std::vector<uint32_t>;

double surveyOrient(const SurveyPoint& a, const SurveyPoint& b, const SurveyPoint& c) {
    return (b.first - a.first) * (c.second - a.second) - (b.second - a.second) * (c.first - a.first);
}

// Collinear test with a relative tolerance so near-degenerate doubles (rebased/scaled coordinates)
// are still recognised; exact dyadic inputs give exactly zero here.
bool surveyCollinear(const SurveyPoint& a, const SurveyPoint& b, const SurveyPoint& p) {
    const double area = surveyOrient(a, b, p);
    const double extent = std::abs(b.first - a.first) + std::abs(b.second - a.second) + std::abs(p.first - a.first) +
                          std::abs(p.second - a.second);
    return std::abs(area) <= 1e-12 * extent * extent + 1e-12;
}

bool surveyOnSegment(const SurveyPoint& a, const SurveyPoint& b, const SurveyPoint& p) {
    return p.first >= std::min(a.first, b.first) && p.first <= std::max(a.first, b.first) &&
           p.second >= std::min(a.second, b.second) && p.second <= std::max(a.second, b.second);
}

// Signed ring area computed as a fan from ring[0], so a large coordinate origin does not cancel.
double surveyRingArea(const SurveyRing& ring) {
    if (ring.size() < 3) return 0;
    double twice = 0;
    for (std::size_t i = 1; i + 1 < ring.size(); i++) twice += surveyOrient(ring[0], ring[i], ring[i + 1]);
    return twice / 2;
}

double surveyRingPerimeter(const SurveyRing& ring) {
    if (ring.size() < 2) return 0;
    double sum = 0;
    for (std::size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++)
        sum += std::hypot(ring[i].first - ring[j].first, ring[i].second - ring[j].second);
    return sum;
}

// 1 = strictly inside, 0 = strictly outside, -1 = on the boundary.
int surveyPointInRing(const SurveyRing& ring, const SurveyPoint& p) {
    bool inside = false;
    for (std::size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
        const SurveyPoint& a = ring[j];
        const SurveyPoint& b = ring[i];
        if (surveyCollinear(a, b, p) && surveyOnSegment(a, b, p)) return -1;
        if ((a.second > p.second) != (b.second > p.second)) {
            const double x = a.first + (p.second - a.second) * (b.first - a.first) / (b.second - a.second);
            if (x > p.first) inside = !inside;
        }
    }
    return inside ? 1 : 0;
}

bool surveyOnRingEdge(const SurveyRing& ring, const SurveyPoint& p) {
    for (std::size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++)
        if (surveyCollinear(ring[j], ring[i], p) && surveyOnSegment(ring[j], ring[i], p)) return true;
    return false;
}

// Whether the straight segment a-b is fully covered by (collinear runs of) the outline. Boundary
// edges of a correct mesh are sub-segments of outline edges, possibly spanning several collinear
// ones when redundant survey points were dropped.
bool surveySegmentCovered(const SurveyPoint& a, const SurveyPoint& b, const SurveyRing& ring) {
    const double dx = b.first - a.first;
    const double dy = b.second - a.second;
    const double length2 = dx * dx + dy * dy;
    if (length2 == 0) return true;

    std::vector<std::pair<double, double>> spans;
    for (std::size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
        const SurveyPoint& p = ring[j];
        const SurveyPoint& q = ring[i];
        if (!surveyCollinear(a, b, p) || !surveyCollinear(a, b, q)) continue;
        const double tp = ((p.first - a.first) * dx + (p.second - a.second) * dy) / length2;
        const double tq = ((q.first - a.first) * dx + (q.second - a.second) * dy) / length2;
        const double lo = std::max(std::min(tp, tq), 0.0);
        const double hi = std::min(std::max(tp, tq), 1.0);
        if (hi > lo) spans.emplace_back(lo, hi);
    }
    std::sort(spans.begin(), spans.end());
    double reach = 0;
    for (const auto& span : spans) {
        if (span.first > reach + 1e-12) return false;
        reach = std::max(reach, span.second);
    }
    return reach >= 1 - 1e-12;
}

bool surveyOnTriangleEdge(const SurveyRing& ring, const SurveyIndices& indices, const SurveyPoint& p) {
    for (std::size_t t = 0; t < indices.size() / 3; t++)
        for (std::size_t k = 0; k < 3; k++) {
            const SurveyPoint& a = ring[indices[3 * t + k]];
            const SurveyPoint& b = ring[indices[3 * t + (k + 1) % 3]];
            if (surveyCollinear(a, b, p) && surveyOnSegment(a, b, p)) return true;
        }
    return false;
}

std::size_t surveyTriangleCountAt(const SurveyRing& ring, const SurveyIndices& indices, const SurveyPoint& p) {
    std::size_t count = 0;
    for (std::size_t t = 0; t < indices.size() / 3; t++) {
        const SurveyPoint& a = ring[indices[3 * t]];
        const SurveyPoint& b = ring[indices[3 * t + 1]];
        const SurveyPoint& c = ring[indices[3 * t + 2]];
        if (surveyOrient(a, b, p) > 0 && surveyOrient(b, c, p) > 0 && surveyOrient(c, a, p) > 0) count++;
    }
    return count;
}

// Separating-axis test: do the interiors of two faces overlap with positive area?
bool surveyTrianglesOverlap(const SurveyRing& ring, const SurveyIndices& indices, std::size_t t, std::size_t u) {
    const SurveyPoint triA[3] = {ring[indices[3 * t]], ring[indices[3 * t + 1]], ring[indices[3 * t + 2]]};
    const SurveyPoint triB[3] = {ring[indices[3 * u]], ring[indices[3 * u + 1]], ring[indices[3 * u + 2]]};
    for (int pass = 0; pass < 2; pass++) {
        const SurveyPoint* edges = pass == 0 ? triA : triB;
        for (int k = 0; k < 3; k++) {
            const double axisX = -(edges[(k + 1) % 3].second - edges[k].second);
            const double axisY = edges[(k + 1) % 3].first - edges[k].first;
            double minA = std::numeric_limits<double>::max(), maxA = -minA;
            double minB = minA, maxB = maxA;
            for (int m = 0; m < 3; m++) {
                const double pa = triA[m].first * axisX + triA[m].second * axisY;
                const double pb = triB[m].first * axisX + triB[m].second * axisY;
                minA = std::min(minA, pa);
                maxA = std::max(maxA, pa);
                minB = std::min(minB, pb);
                maxB = std::max(maxB, pb);
            }
            if (!(maxA > minB && maxB > minA)) return false;
        }
    }
    return true;
}

double surveyMeshArea(const SurveyRing& ring, const SurveyIndices& indices) {
    double total = 0;
    for (std::size_t t = 0; t + 2 < indices.size(); t += 3)
        total += surveyOrient(ring[indices[t]], ring[indices[t + 1]], ring[indices[t + 2]]) / 2;
    return total;
}

SurveyRing surveyTransformed(const SurveyRing& ring, double scale, double originX, double originY) {
    SurveyRing out;
    out.reserve(ring.size());
    for (const auto& p : ring) out.emplace_back(p.first * scale + originX, p.second * scale + originY);
    return out;
}

// Insert `extra` integer survey points spread along the (rectilinear) outline edges. Produces exactly
// ring.size() + extra vertices, up to the available edge length.
SurveyRing surveyDensified(const SurveyRing& ring, std::size_t extra) {
    SurveyRing out;
    const std::size_t n = ring.size();
    for (std::size_t i = 0; i < n; i++) {
        const SurveyPoint& a = ring[i];
        const SurveyPoint& b = ring[(i + 1) % n];
        out.push_back(a);
        const double dx = b.first - a.first;
        const double dy = b.second - a.second;
        const int length = static_cast<int>(std::abs(dx) + std::abs(dy));
        const std::size_t capacity = length > 1 ? static_cast<std::size_t>(length - 1) : std::size_t{0};
        const std::size_t take = std::min(extra, capacity);
        extra -= take;
        const double stepX = dx > 0 ? 1.0 : dx < 0 ? -1.0 : 0.0;
        const double stepY = dy > 0 ? 1.0 : dy < 0 ? -1.0 : 0.0;
        for (std::size_t k = 1; k <= take; k++) {
            const std::size_t position = (k * static_cast<std::size_t>(length)) / (take + 1);
            out.emplace_back(a.first + stepX * static_cast<double>(position),
                             a.second + stepY * static_cast<double>(position));
        }
    }
    return out;
}

// A parcel with a long, narrow, upward-opening notch (19 < x < 21, y > 10).
SurveyRing surveyParcelA() {
    return {{0, 0}, {40, 0}, {40, 30}, {21, 30}, {21, 10}, {19, 10}, {19, 30}, {0, 30}};
}

// A parcel with a thin slot cut in from the right edge (10 < x < 60, 24 < y < 26).
SurveyRing surveyParcelB() {
    return {{0, 0}, {60, 0}, {60, 24}, {10, 24}, {10, 26}, {60, 26}, {60, 50}, {0, 50}};
}

struct MeshAudit {
    std::size_t triangles = 0;
    bool wellFormed = true;
    std::size_t outOfRange = 0;
    std::size_t repeatedVertex = 0;
    std::size_t nonConvex = 0;
    std::size_t duplicateDirectedEdge = 0;
    std::size_t nonManifoldEdge = 0;
    std::size_t faceComponents = 0;
    std::size_t boundaryOffOutline = 0;
    double boundaryLength = 0;
    double ringPerimeter = 0;
    double meshArea = 0;
    double ringArea = 0;
    std::size_t overlappingPairs = 0;
    std::size_t uncoveredSamples = 0;
    std::size_t multiplyCoveredSamples = 0;
    std::size_t exteriorCoveredSamples = 0;
    std::size_t samples = 0;

    bool ok() const {
        if (!wellFormed) return false;
        const double perimeterTolerance = 1e-9 * std::max(1.0, ringPerimeter);
        const double areaTolerance = 1e-9 * std::max(1.0, std::abs(ringArea));
        const std::size_t expectedComponents = triangles == 0 ? 0 : 1;
        return outOfRange == 0 && repeatedVertex == 0 && nonConvex == 0 && duplicateDirectedEdge == 0 &&
               nonManifoldEdge == 0 && faceComponents == expectedComponents && boundaryOffOutline == 0 &&
               std::abs(boundaryLength - ringPerimeter) <= perimeterTolerance &&
               std::abs(meshArea - std::abs(ringArea)) <= areaTolerance && overlappingPairs == 0 &&
               uncoveredSamples == 0 && multiplyCoveredSamples == 0 && exteriorCoveredSamples == 0;
    }

    std::string summary() const {
        std::ostringstream out;
        out << "triangles=" << triangles << " oob=" << outOfRange << " repeated=" << repeatedVertex
            << " nonConvex=" << nonConvex << " dupEdge=" << duplicateDirectedEdge << " nonManifold=" << nonManifoldEdge
            << " components=" << faceComponents << " boundaryOff=" << boundaryOffOutline
            << " boundaryLen=" << boundaryLength << " perimeter=" << ringPerimeter << " meshArea=" << meshArea
            << " ringArea=" << ringArea << " overlaps=" << overlappingPairs << " uncovered=" << uncoveredSamples
            << " multiCovered=" << multiplyCoveredSamples << " exteriorCovered=" << exteriorCoveredSamples
            << " samples=" << samples;
        return out.str();
    }
};

MeshAudit surveyAudit(const SurveyRing& ring, const SurveyIndices& indices) {
    MeshAudit audit;
    audit.ringArea = surveyRingArea(ring);
    audit.ringPerimeter = surveyRingPerimeter(ring);
    if (indices.size() % 3 != 0) {
        audit.wellFormed = false;
        return audit;
    }
    audit.triangles = indices.size() / 3;
    const std::size_t vertexCount = ring.size();

    std::set<std::pair<uint32_t, uint32_t>> directed;
    std::map<std::pair<uint32_t, uint32_t>, std::size_t> undirected;
    for (std::size_t i = 0; i < indices.size(); i++)
        if (static_cast<std::size_t>(indices[i]) >= vertexCount) audit.outOfRange++;

    for (std::size_t t = 0; t < audit.triangles; t++) {
        const uint32_t ia = indices[3 * t];
        const uint32_t ib = indices[3 * t + 1];
        const uint32_t ic = indices[3 * t + 2];
        if (ia == ib || ib == ic || ic == ia) audit.repeatedVertex++;
        for (std::size_t k = 0; k < 3; k++) {
            const uint32_t from = indices[3 * t + k];
            const uint32_t to = indices[3 * t + (k + 1) % 3];
            if (!directed.insert({from, to}).second) audit.duplicateDirectedEdge++;
            undirected[from < to ? std::make_pair(from, to) : std::make_pair(to, from)]++;
        }
        if (static_cast<std::size_t>(ia) < vertexCount && static_cast<std::size_t>(ib) < vertexCount &&
            static_cast<std::size_t>(ic) < vertexCount) {
            const double twiceArea = surveyOrient(ring[ia], ring[ib], ring[ic]);
            audit.meshArea += twiceArea / 2;
            if (twiceArea <= 0) audit.nonConvex++;
        }
    }
    for (const auto& entry : undirected)
        if (entry.second > 2) audit.nonManifoldEdge++;

    // Everything below indexes the outline through the face indices; bail out on a bad index first.
    if (audit.outOfRange != 0) return audit;

    // Dual connectivity: union faces that share an undirected edge; a valid simple-polygon mesh is one
    // component, i.e. any face can reach any other by walking across shared edges.
    std::vector<std::size_t> parent(audit.triangles);
    for (std::size_t i = 0; i < audit.triangles; i++) parent[i] = i;
    auto findRoot = [&parent](std::size_t x) {
        while (parent[x] != x) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    };
    std::map<std::pair<uint32_t, uint32_t>, std::size_t> firstOwner;
    for (std::size_t t = 0; t < audit.triangles; t++)
        for (std::size_t k = 0; k < 3; k++) {
            const uint32_t from = indices[3 * t + k];
            const uint32_t to = indices[3 * t + (k + 1) % 3];
            const auto it = firstOwner.find(from < to ? std::make_pair(from, to) : std::make_pair(to, from));
            if (it == firstOwner.end()) {
                firstOwner.emplace(from < to ? std::make_pair(from, to) : std::make_pair(to, from), t);
            } else {
                const std::size_t a = findRoot(it->second);
                const std::size_t b = findRoot(t);
                if (a != b) parent[a] = b;
            }
        }
    std::set<std::size_t> roots;
    for (std::size_t t = 0; t < audit.triangles; t++) roots.insert(findRoot(t));
    audit.faceComponents = roots.size();

    // The outer boundary must lie on the parcel boundary and, in total length, cover all of it.
    for (const auto& entry : undirected) {
        if (entry.second != 1) continue;
        const SurveyPoint& a = ring[entry.first.first];
        const SurveyPoint& b = ring[entry.first.second];
        if (!surveySegmentCovered(a, b, ring)) audit.boundaryOffOutline++;
        audit.boundaryLength += std::hypot(b.first - a.first, b.second - a.second);
    }

    // No two faces may overlap in their interiors.
    for (std::size_t t = 0; t < audit.triangles; t++)
        for (std::size_t u = t + 1; u < audit.triangles; u++)
            if (surveyTrianglesOverlap(ring, indices, t, u)) audit.overlappingPairs++;

    // Half-unit grid sampling: interior strictly inside exactly one face, exterior inside none.
    double minX = ring.front().first, maxX = minX;
    double minY = ring.front().second, maxY = minY;
    for (const auto& p : ring) {
        minX = std::min(minX, p.first);
        maxX = std::max(maxX, p.first);
        minY = std::min(minY, p.second);
        maxY = std::max(maxY, p.second);
    }
    for (double y = minY + 0.25; y < maxY; y += 0.5)
        for (double x = minX + 0.25; x < maxX; x += 0.5) {
            const SurveyPoint sample{x, y};
            if (surveyOnRingEdge(ring, sample) || surveyOnTriangleEdge(ring, indices, sample)) continue;
            const std::size_t cover = surveyTriangleCountAt(ring, indices, sample);
            const int where = surveyPointInRing(ring, sample);
            audit.samples++;
            if (where == 1) {
                if (cover == 0) audit.uncoveredSamples++;
                if (cover > 1) audit.multiplyCoveredSamples++;
            } else if (where == 0 && cover > 0) {
                audit.exteriorCoveredSamples++;
            }
        }

    return audit;
}

} // namespace

// Same parcel, survey points added and removed so the vertex count steps across the 80-vertex
// spatial-index threshold in both directions, all on one reused triangulator.
TEST(EditSession, SurveyPointEditsCrossSpatialIndexThreshold) {
    const SurveyRing parcel = surveyParcelA();
    mapbox::detail::Earcut<uint32_t> tess;
    const std::size_t extras[] = {0, 72, 73, 172, 73, 0};
    for (const std::size_t extra : extras) {
        const SurveyRing edited = surveyDensified(parcel, extra);
        ASSERT_EQ(edited.size(), 8u + extra);
        tess(SurveyPolygon{surveyTransformed(edited, 1.0, 0.0, 0.0)});

        EXPECT_EQ(tess.vertices, edited.size()) << "vertex counter must track the current outline";
        const MeshAudit audit = surveyAudit(edited, tess.indices);
        EXPECT_TRUE(audit.ok()) << "extra=" << extra << " (" << edited.size() << " vertices) " << audit.summary();
    }
}

// Switching parcels changes both the outline and the coordinate origin/scale. A rebuild must discard
// the previous outline entirely — in particular its (larger) vertex count must not leak into a
// smaller parcel's index range.
TEST(EditSession, ParcelSwitchRebasesOriginAndScaleWithoutLeakingOutline) {
    const SurveyRing aSparse = surveyParcelA();
    const SurveyRing aDense = surveyDensified(aSparse, 172);
    const SurveyRing bSparse = surveyParcelB();
    const SurveyRing bDense = surveyDensified(bSparse, 312);
    ASSERT_EQ(aSparse.size(), 8u);
    ASSERT_EQ(aDense.size(), 180u);
    ASSERT_EQ(bSparse.size(), 8u);
    ASSERT_EQ(bDense.size(), 320u);

    struct Step {
        const SurveyRing* parcel;
        double scale;
        double originX;
        double originY;
    };
    const std::vector<Step> steps = {
        {&aSparse, 1.0, 0.0, 0.0},
        {&aDense, 4.0, 1000000.0, -2000000.0},
        {&bSparse, 0.25, -3000000.0, 500000.0},
        {&bDense, 8.0, -800000.0, 300000.0},
        {&aSparse, 0.25, 123456.5, -654321.5},
        {&bDense, 1.0, 0.0, 0.0},
        {&aDense, 2.0, -1000000.0, 1000000.0},
        {&bSparse, 4.0, 2000000.0, -4000000.0},
    };

    mapbox::detail::Earcut<uint32_t> tess;
    for (std::size_t i = 0; i < steps.size(); i++) {
        const Step& step = steps[i];
        tess(SurveyPolygon{surveyTransformed(*step.parcel, step.scale, step.originX, step.originY)});

        EXPECT_EQ(tess.vertices, step.parcel->size()) << "step " << i;
        for (const uint32_t index : tess.indices)
            ASSERT_LT(index, step.parcel->size()) << "step " << i << " references a stale outline vertex";
        const MeshAudit audit = surveyAudit(*step.parcel, tess.indices);
        EXPECT_TRUE(audit.ok()) << "step " << i << " " << audit.summary();
    }
}

// A long, thin notch must remain open to the outside after every rebuild, including the sparse→dense
// transition that flips the spatial index on. Points sampled inside the notch must be covered by no
// face, and must be outside the outline itself.
TEST(EditSession, NarrowNotchStaysOpenAcrossRebuilds) {
    const SurveyRing aSparse = surveyParcelA();
    const SurveyRing aDense = surveyDensified(aSparse, 172);
    const SurveyRing bSparse = surveyParcelB();
    const SurveyRing bDense = surveyDensified(bSparse, 312);

    struct Case {
        const SurveyRing* parcel;
        double scale;
        double originX;
        double originY;
        std::vector<SurveyPoint> notch;
    };
    const std::vector<Case> cases = {
        {&aSparse, 1.0, 0.0, 0.0, {{20, 10.5}, {20, 15}, {20, 20}, {20, 25}, {20, 29.5}}},
        {&aDense, 4.0, 1000000.0, -2000000.0, {{20, 10.5}, {20, 15}, {20, 20}, {20, 25}, {20, 29.5}}},
        {&bSparse, 0.25, -3000000.0, 500000.0, {{10.5, 25}, {20, 25}, {35, 25}, {50, 25}, {59.5, 25}}},
        {&bDense, 8.0, -800000.0, 300000.0, {{10.5, 25}, {20, 25}, {35, 25}, {50, 25}, {59.5, 25}}},
    };

    mapbox::detail::Earcut<uint32_t> tess;
    for (const Case& testCase : cases) {
        tess(SurveyPolygon{surveyTransformed(*testCase.parcel, testCase.scale, testCase.originX, testCase.originY)});
        for (const SurveyPoint& p : testCase.notch) {
            EXPECT_EQ(surveyPointInRing(*testCase.parcel, p), 0)
                << "probe must lie in the notch: " << p.first << "," << p.second;
            EXPECT_EQ(surveyTriangleCountAt(*testCase.parcel, tess.indices, p), 0u)
                << "notch point " << p.first << "," << p.second << " is covered by a face";
        }
    }
}

// A sparse and a densified outline describe the same land. The triangulator may pick different
// diagonals and may leave redundant straight-edge survey points unused, so both meshes are valid
// purely on geometry — the test must never compare their index arrays.
TEST(EditSession, SparseAndDenseOutlinesMayChooseDifferentDiagonals) {
    const SurveyRing sparse = surveyParcelA();
    const SurveyRing dense = surveyDensified(sparse, 172);
    ASSERT_EQ(sparse.size(), 8u);
    ASSERT_EQ(dense.size(), 180u);

    mapbox::detail::Earcut<uint32_t> tess;
    tess(SurveyPolygon{surveyTransformed(sparse, 4.0, 1000000.0, -2000000.0)});
    const SurveyIndices sparseIndices = tess.indices;
    tess(SurveyPolygon{surveyTransformed(dense, 0.25, -3000000.0, 500000.0)});
    const SurveyIndices denseIndices = tess.indices;

    const MeshAudit sparseAudit = surveyAudit(sparse, sparseIndices);
    const MeshAudit denseAudit = surveyAudit(dense, denseIndices);
    EXPECT_TRUE(sparseAudit.ok()) << "sparse: " << sparseAudit.summary();
    EXPECT_TRUE(denseAudit.ok()) << "dense: " << denseAudit.summary();

    // Different vertex sets/face counts, identical covered region.
    EXPECT_NE(sparseIndices.size(), denseIndices.size());
    EXPECT_DOUBLE_EQ(surveyMeshArea(sparse, sparseIndices), surveyMeshArea(dense, denseIndices));
    EXPECT_DOUBLE_EQ(surveyMeshArea(sparse, sparseIndices), surveyRingArea(sparse));
}

// The audit must accept geometrically equivalent meshes that differ in the ways the editor allows:
// the other diagonal of a convex quad, and a mesh that simply omits a redundant survey point sitting
// on a straight edge. Both describe the same land, so both must pass — only genuinely broken meshes
// may fail.
TEST(EditSession, OracleAcceptsAlternateDiagonalsAndDroppedStraightEdgePoints) {
    // Convex quad with its two possible diagonals.
    const SurveyRing quad = {{0, 0}, {2, 0}, {2, 2}, {0, 2}};
    const SurveyIndices diagonal02 = {0, 1, 2, 0, 2, 3};
    const SurveyIndices diagonal13 = {1, 2, 3, 1, 3, 0};
    EXPECT_TRUE(surveyAudit(quad, diagonal02).ok()) << surveyAudit(quad, diagonal02).summary();
    EXPECT_TRUE(surveyAudit(quad, diagonal13).ok()) << surveyAudit(quad, diagonal13).summary();
    EXPECT_DOUBLE_EQ(surveyMeshArea(quad, diagonal02), surveyMeshArea(quad, diagonal13));

    // Pentagon whose middle bottom vertex (index 1) lies on the straight edge 0-2. Using it or dropping
    // it both yield a valid mesh of the same outline.
    const SurveyRing pentagon = {{0, 0}, {1, 0}, {2, 0}, {2, 2}, {0, 2}};
    const SurveyIndices usingCollinear = {0, 1, 4, 1, 2, 4, 2, 3, 4};
    const SurveyIndices droppingCollinear = {0, 2, 3, 0, 3, 4};
    EXPECT_TRUE(surveyAudit(pentagon, usingCollinear).ok()) << surveyAudit(pentagon, usingCollinear).summary();
    const MeshAudit dropped = surveyAudit(pentagon, droppingCollinear);
    EXPECT_TRUE(dropped.ok()) << dropped.summary();
    EXPECT_DOUBLE_EQ(surveyMeshArea(pentagon, usingCollinear), surveyMeshArea(pentagon, droppingCollinear));
}

// The cancellation trap: dropping one face and duplicating an equal-area face elsewhere leaves the
// mesh's signed area exactly unchanged. Equivalence must therefore be judged structurally (coverage,
// boundary, manifoldness), not by area alone.
TEST(EditSession, AreaCancellingMeshesAreNotEquivalent) {
    const SurveyRing square = {{0, 0}, {2, 0}, {2, 2}, {0, 2}};
    const SurveyIndices complete = {0, 1, 2, 0, 2, 3};
    const SurveyIndices cancelled = {0, 1, 2, 0, 1, 2}; // drops {0,2,3}, duplicates {0,1,2}

    ASSERT_DOUBLE_EQ(surveyMeshArea(square, complete), surveyMeshArea(square, cancelled));
    ASSERT_DOUBLE_EQ(surveyMeshArea(square, cancelled), surveyRingArea(square));

    const MeshAudit completeAudit = surveyAudit(square, complete);
    const MeshAudit cancelledAudit = surveyAudit(square, cancelled);
    EXPECT_TRUE(completeAudit.ok()) << completeAudit.summary();
    EXPECT_FALSE(cancelledAudit.ok()) << "area-equal mesh must not be accepted: " << cancelledAudit.summary();
    EXPECT_GT(cancelledAudit.duplicateDirectedEdge, 0u);
    EXPECT_GT(cancelledAudit.overlappingPairs, 0u);
}

INSTANTIATE_TEST_SUITE_P(FixtureTests,
                         EarcutAreaTest,
                         ::testing::ValuesIn(mapbox::fixtures::FixtureTester::collection()),
                         [](const ::testing::TestParamInfo<mapbox::fixtures::FixtureTester*>& paramInfo) {
                             std::string name = paramInfo.param->name;
                             std::replace(name.begin(), name.end(), '-', '_');
                             std::replace(name.begin(), name.end(), '.', '_');
                             return name;
                         });
