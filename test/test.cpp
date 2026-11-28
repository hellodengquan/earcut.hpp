#include <gtest/gtest.h>

#include <algorithm>
#include <iomanip>
#include <locale>
#include <map>
#include <mapbox/earcut.hpp>
#include <sstream>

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

// ---- triangle edge provenance ---------------------------------------------------------------

using EdgePoint = std::pair<double, double>;
using EdgeRing = std::vector<EdgePoint>;
using EdgePolygon = mapbox::fixtures::Polygon<EdgePoint>;

namespace {

std::vector<EdgePoint> flatten(const EdgePolygon& polygon) {
    std::vector<EdgePoint> flat;
    for (const auto& ring : polygon)
        for (const auto& point : ring) flat.push_back(point);
    return flat;
}

// Index in the flattened vertex array at which `ring` starts.
template <typename Polygon>
std::size_t ringOffset(const Polygon& polygon, std::size_t ring) {
    std::size_t offset = 0;
    for (std::size_t r = 0; r < ring; ++r) offset += polygon[r].size();
    return offset;
}

// Midpoint of a directed triangle side. Every reported contour side names exactly the input ring
// edge(s) it was drawn from; checking its midpoint against that ring edge is where a misclassified
// internal connection would show up (a diagonal's midpoint is generally off the ring).
EdgePoint sideMidpoint(const std::vector<EdgePoint>& flat, const std::vector<uint32_t>& indices, std::size_t side) {
    const std::size_t base = side - side % 3;
    const std::size_t next = base + (side + 1) % 3;
    const EdgePoint& a = flat[indices[side]];
    const EdgePoint& b = flat[indices[next]];
    return {(a.first + b.first) / 2, (a.second + b.second) / 2};
}

// The centroid of the input edge `edge` of ring `ring` (directed as the triangle would draw it).
EdgePoint edgeMidpoint(const EdgePolygon& polygon,
                       const mapbox::EdgeSource& source,
                       std::size_t k // which covered edge (0 .. span-1)
) {
    const EdgeRing& ring = polygon[source.ring];
    const std::size_t n = ring.size();
    const std::size_t e = (source.edge + k) % n;
    const EdgePoint& p = ring[e];
    const EdgePoint& q = ring[(e + 1) % n];
    return {(p.first + q.first) / 2, (p.second + q.second) / 2};
}

// Snapshot of earcut's output for a polygon, plus the provenance. `triangleEdgeSources` must agree
// with the combined call exactly, since the two paths classify the same index array.
struct EdgeResult {
    std::vector<uint32_t> indices;
    std::vector<mapbox::EdgeSource> edges;
};

EdgeResult triangulateWithEdges(const EdgePolygon& polygon) {
    const auto combined = mapbox::earcutWithEdges<uint32_t>(polygon);
    const auto standalone = mapbox::triangleEdgeSources(polygon, combined.indices);

    EXPECT_EQ(combined.edges.size(), combined.indices.size()) << "one provenance entry per index";
    EXPECT_EQ(standalone.size(), combined.edges.size()) << "standalone query parallel to indices";
    EXPECT_EQ(combined.indices, mapbox::earcut<uint32_t>(polygon)) << "provenance must not change indices";

    for (std::size_t i = 0; i < combined.edges.size() && i < standalone.size(); ++i) {
        EXPECT_EQ(standalone[i].ring, combined.edges[i].ring) << "entry " << i;
        EXPECT_EQ(standalone[i].edge, combined.edges[i].edge) << "entry " << i;
        EXPECT_EQ(standalone[i].span, combined.edges[i].span) << "entry " << i;
        EXPECT_EQ(standalone[i].reversed, combined.edges[i].reversed) << "entry " << i;
    }

    return {combined.indices, combined.edges};
}

} // namespace

// A square with a square hole: every contour side of the hole must name the hole, all outer sides
// the outer ring, and each side's midpoint must lie on the input edge it reports.
TEST(EarcutEdgeSource, SquareWithHole) {
    const EdgePolygon polygon{
        {{0, 0}, {100, 0}, {100, 100}, {0, 100}},
        {{25, 25}, {75, 25}, {75, 75}, {25, 75}},
    };
    const auto result = triangulateWithEdges(polygon);
    const auto flat = flatten(polygon);

    std::size_t outerSides = 0, holeSides = 0;
    for (std::size_t i = 0; i < result.edges.size(); ++i) {
        const auto& source = result.edges[i];
        if (source.isInternal()) continue;

        ASSERT_LT(source.ring, polygon.size());
        ASSERT_EQ(source.span, 1u) << "square corners are not collinear, so no merging";
        ASSERT_LT(source.edge, polygon[source.ring].size());

        // the side must run between this edge's endpoints (in either direction)
        const EdgeRing& ring = polygon[source.ring];
        const EdgePoint& start = ring[source.edge];
        const EdgePoint& end = ring[(source.edge + 1) % ring.size()];
        const EdgePoint& a = flat[result.indices[i]];
        const std::size_t base = i - i % 3;
        const EdgePoint& b = flat[result.indices[base + (i + 1) % 3]];
        const bool forward = (a == start && b == end);
        const bool backward = (a == end && b == start);
        EXPECT_TRUE(forward || backward) << "side " << i << " does not match its reported ring edge";
        EXPECT_EQ(source.reversed, backward && !forward) << "side " << i;

        const EdgePoint sideMid = sideMidpoint(flat, result.indices, i);
        const EdgePoint edgeMid = edgeMidpoint(polygon, source, 0);
        EXPECT_DOUBLE_EQ(sideMid.first, edgeMid.first);
        EXPECT_DOUBLE_EQ(sideMid.second, edgeMid.second);

        if (source.ring == 0)
            ++outerSides;
        else
            ++holeSides;
    }
    // 8 triangles => 24 sides; the 8 input edges are covered by contour sides, the rest internal.
    EXPECT_GE(outerSides, 4u);
    EXPECT_GE(holeSides, 4u);
}

// Collinear input vertices are collapsed by earcut; a single output side then covers the whole
// straight run. It must report span > 1 with its `edge` at the start of the run, so a caller
// drawing the side still draws every input edge in it.
TEST(EarcutEdgeSource, MergesCollinearRun) {
    // The outer ring's top edge has a redundant midpoint; the mesh must still reproduce it.
    const EdgePolygon polygon{
        {{0, 0}, {50, 0}, {100, 0}, {100, 100}, {0, 100}},
        {{25, 25}, {75, 25}, {75, 75}, {25, 75}},
    };
    const auto result = triangulateWithEdges(polygon);

    bool foundMerged = false;
    for (std::size_t i = 0; i < result.edges.size(); ++i) {
        const auto& source = result.edges[i];
        if (!source.isContour() || source.span < 2) continue;
        foundMerged = true;

        ASSERT_LT(source.edge + source.span, polygon[source.ring].size() + 1);
        // a merged side must run along the whole covered stretch, collinear throughout
        const EdgeRing& ring = polygon[source.ring];
        const EdgePoint& start = ring[source.edge];
        const EdgePoint& end = ring[(source.edge + source.span) % ring.size()];
        for (std::size_t k = 1; k < source.span; ++k) {
            const EdgePoint& mid = ring[(source.edge + k) % ring.size()];
            const double cross = (end.first - start.first) * (mid.second - start.second) -
                                 (end.second - start.second) * (mid.first - start.first);
            EXPECT_NEAR(cross, 0.0, 1e-9);
        }

        const EdgePoint sideMid = sideMidpoint(flatten(polygon), result.indices, i);
        // midpoint must sit on the straight stretch (could be either covered edge's midpoint only
        // when span == 1; for span > 1 check the segment parameter instead)
        const double dx = end.first - start.first, dy = end.second - start.second;
        const double mx = sideMid.first - start.first, my = sideMid.second - start.second;
        const double t = (dx * dx + dy * dy) > 0 ? (dx * mx + dy * my) / (dx * dx + dy * dy) : 0.0;
        EXPECT_GE(t, -1e-9);
        EXPECT_LE(t, 1.0 + 1e-9);
    }
    EXPECT_TRUE(foundMerged) << "the redundant collinear point should be merged into a longer side";
}

// Adjacent faces may share coordinates. Each face is triangulated as its own polygon, and inside a
// polygon a vertex is identified by (ring, index) — never by coordinate — so a side of one face is
// never credited to the identically-placed vertex of the other. Both faces still trace the shared
// seam as a contour side of their own, which is what lets the editor draw the seam on both sides.
TEST(EarcutEdgeSource, SharedCoordinatesKeepRingIdentity) {
    const EdgePoint tl{0, 0}, tr{10, 0}, br{10, 10};
    const EdgePolygon left{{tl, tr, {5, 5}, {0, 10}}};  // shares no coords with the right face except tl/tr
    const EdgePolygon right{{tr, br, {5, 10}, {5, 5}}}; // seam is tr -> {5, 5}

    for (const auto* face : {&left, &right}) {
        const auto result = triangulateWithEdges(*face);
        const auto flat = flatten(*face);

        // every reported side references only vertices of the single ring this polygon has
        for (std::size_t i = 0; i < result.indices.size(); ++i) ASSERT_LT(result.indices[i], flat.size());

        // every contour side's midpoint lies on this face's own contour
        for (std::size_t i = 0; i < result.indices.size(); ++i) {
            if (!result.edges[i].isContour()) continue;
            ASSERT_EQ(result.edges[i].ring, 0u);
            const EdgePoint mid = sideMidpoint(flat, result.indices, i);
            bool onContour = false;
            for (std::size_t e = 0; e < face->at(0).size(); ++e) {
                const EdgePoint& p = face->at(0)[e];
                const EdgePoint& q = face->at(0)[(e + 1) % face->at(0).size()];
                const double cross =
                    (q.first - p.first) * (mid.second - p.second) - (q.second - p.second) * (mid.first - p.first);
                const bool inBox = mid.first >= std::min(p.first, q.first) && mid.first <= std::max(p.first, q.first) &&
                                   mid.second >= std::min(p.second, q.second) &&
                                   mid.second <= std::max(p.second, q.second);
                if (std::abs(cross) < 1e-9 && inBox) onContour = true;
            }
            EXPECT_TRUE(onContour) << "contour side leaves its face's own contour";
        }
    }
}

// A hole's edges must be traced as contour sides of that hole, and any side joining a hole vertex to
// an outer vertex (the hole bridge / slit) is an internal connection, not a contour edge.
TEST(EarcutEdgeSource, HoleContourAndBridge) {
    const EdgePolygon polygon{
        {{-50, 0}, {0, -50}, {50, 0}, {50, 100}, {-50, 100}},
        {{0, 50}, {20, 60}, {20, 80}, {-10, 60}},
    };
    const auto result = triangulateWithEdges(polygon);
    const std::size_t holeStart = polygon[0].size();

    bool holeContour = false;
    for (std::size_t i = 0; i < result.edges.size(); ++i) {
        const std::size_t base = i - i % 3;
        const std::size_t next = base + (i + 1) % 3;
        const bool aHole = result.indices[i] >= holeStart;
        const bool bHole = result.indices[next] >= holeStart;
        if (aHole != bHole) {
            EXPECT_TRUE(result.edges[i].isInternal()) << "cross-ring side " << i << " misreported as contour";
        }
        if (result.edges[i].isContour() && result.edges[i].ring == 1) holeContour = true;
    }
    EXPECT_TRUE(holeContour) << "hole contour should be traced";
}

// A hole vertex that coincides by coordinate with an outer vertex is a different input vertex: the
// side that joins the two rings through it is a bridge (internal), and no contour side may name the
// wrong ring for an endpoint that merely happens to share a position.
TEST(EarcutEdgeSource, TouchingRingsKeepDistinctIdentity) {
    // The outer ring has a notch whose tip is {0, 50}; the hole repeats that exact coordinate.
    const EdgePolygon polygon{
        {{-50, 0}, {0, -50}, {50, 0}, {50, 100}, {0, 50}, {-50, 100}},
        {{0, 50}, {20, 60}, {20, 80}, {-10, 60}},
    };
    const auto result = triangulateWithEdges(polygon);
    ASSERT_FALSE(result.indices.empty());

    const std::size_t holeStart = polygon[0].size();
    for (std::size_t i = 0; i < result.edges.size(); ++i) {
        const auto& source = result.edges[i];
        if (!source.isContour()) continue;

        // a contour side's endpoints must both be vertices of the ring it names (by flat index)
        const std::size_t ringStart = (source.ring == 0) ? 0 : holeStart;
        const std::size_t ringEnd = ringStart + polygon[source.ring].size();
        const std::size_t base = i - i % 3;
        const std::size_t next = base + (i + 1) % 3;
        EXPECT_GE(result.indices[i], ringStart) << "side " << i << " borrows a vertex from another ring";
        EXPECT_LT(result.indices[i], ringEnd) << "side " << i << " borrows a vertex from another ring";
        EXPECT_GE(result.indices[next], ringStart) << "side " << i << " borrows a vertex from another ring";
        EXPECT_LT(result.indices[next], ringEnd) << "side " << i << " borrows a vertex from another ring";

        // when both endpoints are the same position, they must still be the named ring's own vertices
        if (result.indices[i] == holeStart || result.indices[next] == holeStart) {
            EXPECT_EQ(source.ring, 1u) << "the shared position is the hole's vertex here";
        }
    }
}

// For a hole-free polygon and polygons with a clean hole, every input edge — outer and hole — is
// covered by some contour side, and every side read back as contour lies on an input edge. This is
// the guarantee the mesh editor relies on: walking the contour sides reproduces the whole submitted
// outline with no gaps and adds no outline the art did not submit.
TEST(EarcutEdgeSource, EveryInputEdgeCovered) {
    const std::vector<EdgePolygon> polygons{
        {{{-50, 0}, {0, -40}, {50, 0}, {40, 30}, {10, 20}, {0, 60}, {-10, 20}, {-40, 30}}},
        {{{0, 0}, {100, 0}, {100, 100}, {0, 100}}, {{25, 25}, {75, 25}, {75, 75}, {25, 75}}},
        {{{-80, -80}, {80, -80}, {80, 80}, {-80, 80}}, {{-30, -10}, {-10, -40}, {20, -20}, {10, 10}}},
    };
    for (const auto& polygon : polygons) {
        const auto result = triangulateWithEdges(polygon);
        ASSERT_FALSE(result.indices.empty());

        std::vector<std::vector<char>> covered(polygon.size());
        for (std::size_t r = 0; r < polygon.size(); ++r) covered[r].assign(polygon[r].size(), 0);
        for (const auto& source : result.edges) {
            if (!source.isContour()) continue;
            const std::size_t n = polygon[source.ring].size();
            for (std::uint32_t k = 0; k < source.span; ++k) covered[source.ring][(source.edge + k) % n] = 1;
        }
        for (std::size_t r = 0; r < polygon.size(); ++r)
            for (std::size_t e = 0; e < polygon[r].size(); ++e)
                EXPECT_TRUE(covered[r][e]) << "ring " << r << " edge " << e << " not covered";

        // every contour side must lie on an input edge of the ring it names
        const auto flat = flatten(polygon);
        for (std::size_t i = 0; i < result.indices.size(); ++i) {
            const auto& source = result.edges[i];
            if (!source.isContour()) continue;
            const EdgeRing& ring = polygon[source.ring];
            const std::size_t n = ring.size();
            const EdgePoint& head = ring[source.edge];
            const EdgePoint& tail = ring[(source.edge + source.span) % n];
            const EdgePoint mid = sideMidpoint(flat, result.indices, i);

            // midpoint on the head-tail segment (the merged run is straight by construction)
            const double cross = (tail.first - head.first) * (mid.second - head.second) -
                                 (tail.second - head.second) * (mid.first - head.first);
            const bool inBox =
                mid.first >= std::min(head.first, tail.first) && mid.first <= std::max(head.first, tail.first) &&
                mid.second >= std::min(head.second, tail.second) && mid.second <= std::max(head.second, tail.second);
            EXPECT_NEAR(cross, 0.0, 1e-9) << "ring " << source.ring << " contour side " << i << " off its run";
            EXPECT_TRUE(inBox) << "ring " << source.ring << " contour side " << i << " outside its run";
        }
    }
}

// Provenance is a pure function of (input polygon, index array): it also works after refine(), which
// only flips interior edges. The contour sides of the refined mesh must still name the same input
// ring edges as the unrefined mesh (same set of covered input edges, since refine never moves a
// boundary vertex).
TEST(EarcutEdgeSource, SurvivesRefine) {
    const EdgePolygon polygon{{{-50, 0}, {0, -40}, {50, 0}, {40, 30}, {10, 20}, {0, 60}, {-10, 20}, {-40, 30}}};
    std::vector<EdgePoint> flat = flatten(polygon);

    auto indices = mapbox::earcut<uint32_t>(polygon);
    const auto before = mapbox::triangleEdgeSources(polygon, indices);
    mapbox::refine(indices, flat);
    const auto after = mapbox::triangleEdgeSources(polygon, indices);

    ASSERT_EQ(after.size(), indices.size());

    auto coveredEdges = [&](const std::vector<mapbox::EdgeSource>& sources) {
        std::vector<std::pair<uint32_t, uint32_t>> edges; // (ring, edge)
        for (const auto& source : sources)
            if (source.isContour())
                for (std::uint32_t k = 0; k < source.span; ++k)
                    edges.emplace_back(source.ring, (source.edge + k) % polygon[source.ring].size());
        std::sort(edges.begin(), edges.end());
        edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
        return edges;
    };
    EXPECT_EQ(coveredEdges(before), coveredEdges(after)) << "refine changed which input edges are drawn";

    // no internal side of the refined mesh may run along an input edge
    for (std::size_t i = 0; i < indices.size(); ++i) {
        if (!after[i].isContour()) continue;
        const std::size_t base = i - i % 3;
        const std::size_t next = base + (i + 1) % 3;
        const std::size_t n = polygon[after[i].ring].size();
        const std::size_t expectStart = after[i].reversed ? (after[i].edge + after[i].span) % n : after[i].edge;
        const std::size_t expectEnd = after[i].reversed ? after[i].edge : (after[i].edge + after[i].span) % n;
        EXPECT_EQ(indices[i], expectStart);
        EXPECT_EQ(indices[next], expectEnd);
    }
}

// Provenance must not perturb triangulation: compared side by side with plain earcut on the complex
// fixtures (including the MVT corpus), the indices are identical.
TEST(EarcutEdgeSource, DoesNotChangeIndices) {
    for (auto* fixture : mapbox::fixtures::FixtureTester::collection()) {
        if (fixture->expectedTriangles == 0) continue;
        const auto& polygon = fixture->polygon();
        const auto plain = mapbox::earcut<uint32_t>(polygon);
        const auto withEdges = mapbox::earcutWithEdges<uint32_t>(polygon);
        EXPECT_EQ(withEdges.indices, plain) << fixture->name;
        EXPECT_EQ(withEdges.edges.size(), plain.size()) << fixture->name;
        for (const auto& source : withEdges.edges) {
            if (source.isContour()) {
                ASSERT_LT(source.ring, polygon.size()) << fixture->name;
                ASSERT_GE(source.span, 1u) << fixture->name;
                ASSERT_LT(source.edge, polygon[source.ring].size()) << fixture->name;
            }
        }
    }
}

// Every contour side reported for the MVT fixtures must be the claimed ring edge: its endpoints
// name that input edge (in the reported direction), so painting it reproduces exactly the submitted
// outline. The corpus is integer, so the index comparison is exact.
TEST(EarcutEdgeSource, MvtContourSidesLieOnTheirRingEdges) {
    std::size_t contourSides = 0, internalSides = 0;
    for (const auto& feature : mapbox::fixtures::mvtFixture()) {
        const auto& polygon = feature.polygon;
        const auto indices = mapbox::earcut<uint32_t>(polygon);
        const auto sources = mapbox::triangleEdgeSources(polygon, indices);

        for (std::size_t i = 0; i < sources.size(); ++i) {
            const auto& source = sources[i];
            if (source.isInternal()) {
                ++internalSides;
                continue;
            }
            ++contourSides;
            if (source.ring >= polygon.size() || source.span == 0 || source.edge >= polygon[source.ring].size()) {
                ADD_FAILURE() << "malformed source";
                continue;
            }
            const std::size_t n = polygon[source.ring].size();
            const std::size_t ringStart = ringOffset(polygon, source.ring);
            const std::size_t base = i - i % 3;
            const std::size_t next = base + (i + 1) % 3;
            const std::size_t ia = indices[i] - ringStart;
            const std::size_t ib = indices[next] - ringStart;
            ASSERT_LT(ia, n) << "side endpoint outside its ring";
            ASSERT_LT(ib, n) << "side endpoint outside its ring";

            const std::size_t expectStart = source.reversed ? (source.edge + source.span) % n : source.edge;
            const std::size_t expectEnd = source.reversed ? source.edge : (source.edge + source.span) % n;
            EXPECT_EQ(ia, expectStart) << "contour side start does not match its ring edge";
            EXPECT_EQ(ib, expectEnd) << "contour side end does not match its ring edge";
        }
    }
    EXPECT_GT(contourSides, 0u);
    EXPECT_GT(internalSides, 0u);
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
