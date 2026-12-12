#include <array>

#include <catch2/catch_test_macros.hpp>

#include <roofer/reconstruction/ArrangementDissolver.hpp>
#include <roofer/reconstruction/ElevationProvider.hpp>

namespace {
  roofer::Arrangement_2 rectangle_arrangement(roofer::EPECK::FT x = 0,
                                              roofer::EPECK::FT width = 10) {
    using roofer::Point_2;
    using roofer::Segment_2;

    roofer::Arrangement_2 arrangement;
    std::array<Point_2, 4> points = {Point_2(x, 0), Point_2(x + width, 0),
                                     Point_2(x + width, 10), Point_2(x, 10)};
    for (size_t i = 0; i < points.size(); ++i) {
      CGAL::insert(arrangement,
                   Segment_2(points[i], points[(i + 1) % points.size()]));
    }

    for (auto face : arrangement.face_handles()) {
      if (face->is_unbounded()) continue;
      face->data().in_footprint = true;
      face->data().segid = 1;
    }
    return arrangement;
  }

  roofer::RasterTools::Raster empty_heightfield() {
    roofer::RasterTools::Raster raster(1, -1, 11, -1, 11);
    raster.prefill_arrays(roofer::RasterTools::MIN);
    return raster;
  }
}  // namespace

TEST_CASE("terrain clipping classifies a face narrower than float precision") {
  auto arrangement =
      rectangle_arrangement(1000000, roofer::EPECK::FT(1) / 1000000000);
  for (auto face : arrangement.face_handles()) {
    if (!face->is_unbounded()) face->data().plane = roofer::Plane(0, 0, 1, 0);
  }
  auto dissolver = roofer::reconstruction::createArrangementDissolver();
  dissolver->compute(
      arrangement, empty_heightfield(), 5.0F,
      {.dissolve_segment_edges = false, .dissolve_outside_footprint = false});

  size_t ground_faces = 0;
  for (auto face : arrangement.face_handles()) {
    if (face->is_unbounded()) continue;
    ++ground_faces;
    CHECK(face->data().is_ground);
    CHECK_FALSE(face->data().in_footprint);
    CHECK_FALSE(face->data().is_footprint_hole);
  }
  CHECK(ground_faces == 1);
}

TEST_CASE("terrain clipping marks a boundary subface as ground") {
  auto arrangement = rectangle_arrangement();
  for (auto face : arrangement.face_handles()) {
    if (!face->is_unbounded()) face->data().plane = roofer::Plane(1, 0, -1, 0);
  }

  auto elevation_provider =
      roofer::reconstruction::createElevationProvider(5.0F);
  auto dissolver = roofer::reconstruction::createArrangementDissolver();
  auto heightfield = empty_heightfield();
  dissolver->compute(
      arrangement, heightfield, *elevation_provider,
      {.dissolve_segment_edges = false, .dissolve_outside_footprint = false});

  size_t roof_faces = 0;
  size_t ground_faces = 0;
  for (auto face : arrangement.face_handles()) {
    if (face->is_unbounded()) continue;
    if (face->data().in_footprint) {
      ++roof_faces;
      // The surviving sloped roof has z = x on the open interval (5, 10).
      CHECK(face->data().elevation_70p > 5);
      CHECK(face->data().elevation_70p < 10);
    }
    if (face->data().is_ground) {
      ++ground_faces;
      CHECK_FALSE(face->data().in_footprint);
      CHECK_FALSE(face->data().is_footprint_hole);
    }
  }
  CHECK(roof_faces == 1);
  CHECK(ground_faces == 1);
}

TEST_CASE("terrain clipping marks an enclosed subface as a footprint hole") {
  auto arrangement = rectangle_arrangement();
  for (auto face : arrangement.face_handles()) {
    if (!face->is_unbounded()) face->data().plane = roofer::Plane(0, 0, 1, -5);
  }

  roofer::LinearRing terrain;
  terrain.insert(terrain.end(),
                 {{0, 0, 0}, {10, 0, 0}, {10, 10, 0}, {0, 10, 0}, {5, 5, 10}});
  auto terrain_cdt = roofer::proj_tri_util::cdt_from_linearing(terrain);
  auto elevation_provider =
      roofer::reconstruction::createElevationProvider(terrain_cdt);
  auto dissolver = roofer::reconstruction::createArrangementDissolver();
  auto heightfield = empty_heightfield();
  dissolver->compute(
      arrangement, heightfield, *elevation_provider,
      {.dissolve_segment_edges = false, .dissolve_outside_footprint = false});

  size_t enclosed_ground_faces = 0;
  for (auto face : arrangement.face_handles()) {
    if (face->is_unbounded()) continue;
    if (face->data().is_ground && face->data().is_footprint_hole) {
      ++enclosed_ground_faces;
      CHECK_FALSE(face->data().in_footprint);
    }
  }
  CHECK(enclosed_ground_faces == 1);
}

TEST_CASE("LoD 1.3 compares subpixel faces at their roof elevation") {
  auto arrangement = rectangle_arrangement();
  CGAL::insert_point(arrangement, roofer::Point_2(0, 0.25));
  CGAL::insert_point(arrangement, roofer::Point_2(10, 0.25));
  auto split = CGAL::insert_non_intersecting_curve(
      arrangement, roofer::Segment_2({0, 0.25}, {10, 0.25}));
  auto& a = split->face()->data();
  auto& b = split->twin()->face()->data();
  a.in_footprint = b.in_footprint = true;
  a.segid = 1;
  b.segid = 2;
  a.plane = roofer::Plane(0, 0, 1, -11);
  b.plane = roofer::Plane(0, 0, 1, -10);

  auto raster = empty_heightfield();
  raster.prefill_arrays(roofer::RasterTools::MAX);
  raster.add_point(5, 5, 12, roofer::RasterTools::MAX);
  auto dissolver = roofer::reconstruction::createArrangementDissolver();
  dissolver->compute(arrangement, raster, 2.0F, {.dissolve_step_edges = true});

  REQUIRE(arrangement.number_of_faces() == 2);
  for (auto face : arrangement.face_handles()) {
    if (!face->data().in_footprint) continue;
    CHECK(face->data().pixel_count == 1);
    CHECK(face->data().elevation_70p == 12);
    CHECK(face->data().elevation_97p == 12);
  }
}

TEST_CASE("unsampled roof elevations come from the plane or terrain") {
  auto arrangement = rectangle_arrangement();
  float expected = 12;
  for (auto face : arrangement.face_handles()) {
    if (face->is_unbounded()) continue;
    SECTION("assigned roof plane") {
      face->data().plane = roofer::Plane(0, 0, 2, -24);
    }
    SECTION("vertical plane") {
      face->data().plane = roofer::Plane(1, 0, 0, -5);
      expected = 2;
    }
    SECTION("unassigned segment") {
      face->data().segid = 0;
      expected = 2;
    }
  }

  auto raster = empty_heightfield();
  raster.prefill_arrays(roofer::RasterTools::MAX);
  auto dissolver = roofer::reconstruction::createArrangementDissolver();
  dissolver->compute(arrangement, raster, 2.0F, {.dissolve_step_edges = true});

  REQUIRE(arrangement.number_of_faces() == 2);
  for (auto face : arrangement.face_handles()) {
    const auto& data = face->data();
    if (!data.in_footprint) continue;
    CHECK(data.pixel_count == 0);
    CHECK(data.data_coverage == 0);
    CHECK(data.elevation_min == expected);
    CHECK(data.elevation_50p == expected);
    CHECK(data.elevation_70p == expected);
    CHECK(data.elevation_97p == expected);
    CHECK(data.elevation_max == expected);
  }
}
