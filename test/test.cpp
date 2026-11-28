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

// ---- polygon-with-holes filling semantics ---------------------------------------------------
//
// A map library feeds building footprints with inner courtyards and narrow entrance notches to
// earcut and paints the resulting triangles. These tests pin the *filling* semantics rather than
// a particular diagonal choice:
//   1. every colorable interior point belongs to exactly one triangle (no gaps, no overlaps),
//   2. enclosed courtyards and notches open to the exterior stay empty,
//   3. the mesh boundary follows the input rings (every contour edge is present and no triangle
//      edge crosses a contour edge transversely), and
//   4. no interior edge cuts across solid material between two holes / across the exterior.
//
// The boundary checks are geometric rather than an exact edge-index match because earcut merges
// a contour edge with the hole-bridge slit into one longer collinear segment while eliminating
// holes; the painted region is unchanged, so the geometry, not the indexing, is the contract.

using FillingPoint = std::pair<double, double>;
using FillingPolygon = mapbox::fixtures::Polygon<FillingPoint>;

// Even-odd containment of a point in a single ring.
static bool pointInRing(const FillingPoint& q, const std::vector<FillingPoint>& ring) {
    bool inside = false;
    for (std::size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
        const double xi = ring[i].first, yi = ring[i].second;
        const double xj = ring[j].first, yj = ring[j].second;
        if (((yi > q.second) != (yj > q.second)) &&
            (q.first < (xj - xi) * (q.second - yi) / (yj - yi) + xi)) {
            inside = !inside;
        }
    }
    return inside;
}

// Point-in-polygon with holes: inside the outer ring and inside no hole ring. A notch open to the
// exterior is simply a concavity of the outer ring, so it reads as outside here as well.
static bool pointInPolygon(const FillingPoint& q, const FillingPolygon& polygon) {
    if (!pointInRing(q, polygon[0])) return false;
    for (std::size_t i = 1; i < polygon.size(); ++i) {
        if (pointInRing(q, polygon[i])) return false;
    }
    return true;
}

static double edgeCross(const FillingPoint& a, const FillingPoint& b, const FillingPoint& c) {
    return (b.first - a.first) * (c.second - a.second) - (b.second - a.second) * (c.first - a.first);
}

// True when q is collinear with segment ab and lies within its (closed) endpoint bounding box.
static bool pointOnSegment(const FillingPoint& q,
                           const FillingPoint& a,
                           const FillingPoint& b,
                           double eps = 1e-9) {
    return std::fabs(edgeCross(a, b, q)) <= eps &&
           q.first >= std::min(a.first, b.first) - eps &&
           q.first <= std::max(a.first, b.first) + eps &&
           q.second >= std::min(a.second, b.second) - eps &&
           q.second <= std::max(a.second, b.second) + eps;
}

using FillingSegment = std::pair<FillingPoint, FillingPoint>;

static FillingPoint segmentMidpoint(const FillingSegment& segment) {
    return FillingPoint{(segment.first.first + segment.second.first) / 2,
                        (segment.first.second + segment.second.second) / 2};
}

// True only for a transversal crossing of ab and cd: the endpoints of each segment lie strictly
// on opposite sides of the other. Shared endpoints, overlaps and touches do not count, so a
// triangulation that merely meets the contour never trips it.
static bool segmentsProperlyCross(const FillingSegment& ab, const FillingSegment& cd) {
    const double eps = 1e-9;
    const double c1 = edgeCross(ab.first, ab.second, cd.first);
    const double c2 = edgeCross(ab.first, ab.second, cd.second);
    const double c3 = edgeCross(cd.first, cd.second, ab.first);
    const double c4 = edgeCross(cd.first, cd.second, ab.second);
    return ((c1 > eps && c2 < -eps) || (c1 < -eps && c2 > eps)) &&
           ((c3 > eps && c4 < -eps) || (c3 < -eps && c4 > eps));
}

// Half-open triangle membership. A point on a shared edge is assigned to exactly one of the two
// adjacent triangles via the top-edge convention (edges directed downward are open, the rest
// closed), the same tie rule a rasterizer uses. Interior points are inside every oriented edge.
static bool pointInTriangle(const FillingPoint& q,
                            const FillingPoint& a,
                            const FillingPoint& b,
                            const FillingPoint& c) {
    const double eps = 1e-10;
    auto side = [&](const FillingPoint& u, const FillingPoint& v) {
        const double d = edgeCross(u, v, q);
        return v.second > u.second ? d > eps : d >= -eps;
    };
    return side(a, b) && side(b, c) && side(c, a);
}

// Comprehensive filling-semantics check for one footprint. The grid is offset to half-integer
// coordinates so samples never land on the rectilinear input edges; the half-open triangle rule
// then makes every sample's triangle count deterministic.
static void expectFillingSemantics(const FillingPolygon& polygon, std::size_t expectedTriangles) {
    const auto indices = mapbox::earcut<uint32_t>(polygon);
    ASSERT_EQ(indices.size() % 3, 0u);
    EXPECT_EQ(indices.size() / 3, expectedTriangles);

    // earcut never inserts Steiner points: indices address the flattened input vertices in order.
    std::vector<FillingPoint> vertices;
    for (const auto& ring : polygon)
        for (const auto& point : ring) vertices.push_back(point);
    for (uint32_t index : indices) EXPECT_LT(index, vertices.size());

    // (1) The triangles cover exactly the fillable area: outer ring minus the holes.
    EXPECT_DOUBLE_EQ(trianglesArea(vertices, indices), polygonArea(polygon));

    // Materialize the two segment sets in geometric (not index) form.
    std::vector<FillingSegment> contourSegments;
    for (const auto& ring : polygon)
        for (std::size_t i = 0; i < ring.size(); ++i)
            contourSegments.emplace_back(ring[i], ring[(i + 1) % ring.size()]);

    std::vector<FillingSegment> meshSegments;
    meshSegments.reserve(indices.size());
    for (std::size_t t = 0; t < indices.size(); t += 3)
        for (std::size_t k = 0; k < 3; ++k)
            meshSegments.emplace_back(vertices[indices[t + k]], vertices[indices[t + (k + 1) % 3]]);

    // (3) The boundary follows the input contour. earcut may merge a contour edge with a hole
    // bridge into one longer collinear mesh segment, so the check is geometric rather than a
    // verbatim edge match: every contour edge's midpoint must lie on some mesh segment (the wall
    // is present in the triangulation), and no mesh segment may cross a contour edge transversely
    // (no triangle edge cuts through solid material into a courtyard or out of the footprint).
    for (const auto& contour : contourSegments) {
        const FillingPoint midpoint = segmentMidpoint(contour);
        bool covered = false;
        for (const auto& mesh : meshSegments) {
            if (pointOnSegment(midpoint, mesh.first, mesh.second)) {
                covered = true;
                break;
            }
        }
        EXPECT_TRUE(covered) << "input contour edge midpoint is not on any triangle edge";
    }
    for (const auto& mesh : meshSegments) {
        for (const auto& contour : contourSegments) {
            EXPECT_FALSE(segmentsProperlyCross(mesh, contour))
                << "triangle edge crosses an input contour edge, cutting through solid material";
        }
    }

    // (4) Any segment that is not itself a contour edge is an interior edge (earcut's hole bridge
    // included). Its midpoint must lie inside the polygon: a segment crossing a courtyard or
    // reaching into the exterior has an outside midpoint and would show up as a crack through
    // solid material or a triangle leaking into a hole.
    auto samePoint = [](const FillingPoint& a, const FillingPoint& b) {
        return a.first == b.first && a.second == b.second;
    };
    for (const auto& mesh : meshSegments) {
        bool isContour = false;
        for (const auto& contour : contourSegments) {
            const bool sameDirection = samePoint(mesh.first, contour.first) && samePoint(mesh.second, contour.second);
            const bool oppositeDirection =
                samePoint(mesh.first, contour.second) && samePoint(mesh.second, contour.first);
            if (sameDirection || oppositeDirection) {
                isContour = true;
                break;
            }
        }
        if (isContour) continue;
        EXPECT_TRUE(pointInPolygon(segmentMidpoint(mesh), polygon))
            << "interior edge midpoint falls in a hole or outside the polygon";
    }

    // (1)+(2) Pointwise filling over the footprint's bounding box: an interior sample belongs to
    // exactly one triangle, while a sample in a courtyard or an exterior notch belongs to none.
    double minX = polygon[0][0].first, maxX = polygon[0][0].first;
    double minY = polygon[0][0].second, maxY = polygon[0][0].second;
    for (const auto& ring : polygon)
        for (const auto& point : ring) {
            minX = std::min(minX, point.first);
            maxX = std::max(maxX, point.first);
            minY = std::min(minY, point.second);
            maxY = std::max(maxY, point.second);
        }

    constexpr double step = 0.25;
    for (double x = minX + step / 2; x < maxX; x += step) {
        for (double y = minY + step / 2; y < maxY; y += step) {
            const FillingPoint sample{x, y};
            const bool fillable = pointInPolygon(sample, polygon);
            int containing = 0;
            for (std::size_t t = 0; t < indices.size(); t += 3) {
                if (pointInTriangle(sample,
                                    vertices[indices[t]],
                                    vertices[indices[t + 1]],
                                    vertices[indices[t + 2]])) {
                    ++containing;
                }
            }
            if (fillable) {
                EXPECT_EQ(containing, 1)
                    << "interior point (" << x << "," << y << ") covered by " << containing
                    << " triangles (expected exactly 1): gap or overlap";
            } else {
                EXPECT_EQ(containing, 0)
                    << "point (" << x << "," << y
                    << ") in a courtyard/open notch is covered by a triangle: the hole is filled";
            }
        }
    }
}

// A building with a narrow entrance notch open to the exterior (an L/U-shaped footprint). The
// recessed courtyard connects to the outside through the opening at the top, so it must stay
// unpainted even though it is surrounded on three sides by walls.
TEST(EarcutFillingSemantics, OpenNotchStaysEmpty) {
    FillingPolygon polygon{{
        {0, 0}, {10, 0}, {10, 7}, {7, 7}, {7, 10}, {3, 10}, {3, 7}, {0, 7},
    }};
    // 8 outer vertices, no holes: n - 2 triangles for a simple polygon.
    expectFillingSemantics(polygon, 6);
}

// A closed outer wall with one fully enclosed courtyard (a hole). The courtyard has no opening,
// so it is modeled as a hole ring and must remain empty while the wall ring is fully covered.
TEST(EarcutFillingSemantics, EnclosedCourtyardIsACompleteHole) {
    FillingPolygon polygon{
        {{0, 0}, {10, 0}, {10, 10}, {0, 10}},
        {{3, 7}, {7, 7}, {7, 3}, {3, 3}},
    };
    // 8 input vertices with 1 hole; 8 triangles (the hole-bridge slit adds two triangles).
    expectFillingSemantics(polygon, 8);
}

// Two courtyards separated by a narrow strip of solid wall. The bridge edges earcut inserts to
// merge the holes must run through solid material; nothing may span the gap between the holes.
TEST(EarcutFillingSemantics, TwoHolesLeaveSolidCorridorIntact) {
    FillingPolygon polygon{
        {{0, 0}, {10, 0}, {10, 10}, {0, 10}},
        {{2, 7}, {4, 7}, {4, 3}, {2, 3}},
        {{6, 7}, {8, 7}, {8, 3}, {6, 3}},
    };
    // 12 input vertices with 2 holes. earcut heals the collinear edges created while splicing
    // each hole bridge into the outer ring, so the observed count is below n - 2 + 2h (14).
    expectFillingSemantics(polygon, 12);
}

// The full scenario: a footprint with an open entrance notch *and* two enclosed courtyards.
// Exercises hole elimination and the outer concavity together.
TEST(EarcutFillingSemantics, NotchedBuildingWithTwoCourtyards) {
    FillingPolygon polygon{
        {{0, 0}, {12, 0}, {12, 8}, {9, 8}, {9, 12}, {3, 12}, {3, 8}, {0, 8}},
        {{1, 1}, {2.5, 1}, {2.5, 2.5}, {1, 2.5}},
        {{9.5, 1}, {11, 1}, {11, 2.5}, {9.5, 2.5}},
    };
    // 16 input vertices with 2 holes; again below n - 2 + 2h (18) after bridge-edge healing.
    expectFillingSemantics(polygon, 16);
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
