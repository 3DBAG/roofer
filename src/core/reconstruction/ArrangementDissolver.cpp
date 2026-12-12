// Copyright (c) 2018-2026 TU Delft 3D geoinformation group, Ravi Peters (3DGI),
// and Balazs Dukai (3DGI)

// This file is part of roofer (https://github.com/3DBAG/roofer)

// geoflow-roofer was created as part of the 3DBAG project by the TU Delft 3D
// geoinformation group (3d.bk.tudelf.nl) and 3DGI (3dgi.nl)

// geoflow-roofer is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 3 of the License, or (at your option) any
// later version. geoflow-roofer is distributed in the hope that it will be
// useful, but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General
// Public License for more details. You should have received a copy of the GNU
// General Public License along with geoflow-roofer. If not, see
// <https://www.gnu.org/licenses/>.

// Author(s):
// Ravi Peters

#include <algorithm>
#include <cmath>

#include <roofer/reconstruction/ArrangementBase.hpp>
#include <roofer/reconstruction/ArrangementDissolver.hpp>

namespace roofer::reconstruction {

  namespace {
    class Face_data_split_observer : public CGAL::Arr_observer<Arrangement_2> {
     public:
      explicit Face_data_split_observer(Arrangement_2& arrangement)
          : CGAL::Arr_observer<Arrangement_2>(arrangement) {}

      void after_split_face(Face_handle old_face, Face_handle new_face,
                            bool) override {
        new_face->set_data(old_face->data());
      }
    };

    bool touches_footprint_boundary(Face_handle face) {
      auto touches_boundary = [](Ccb_halfedge_circulator edge) {
        auto first = edge;
        do {
          if (!edge->twin()->face()->data().in_footprint) return true;
          edge = edge->next();
        } while (edge != first);
        return false;
      };

      if (touches_boundary(face->outer_ccb())) return true;
      for (auto ccb = face->inner_ccbs_begin(); ccb != face->inner_ccbs_end();
           ++ccb) {
        if (touches_boundary(*ccb)) return true;
      }
      return false;
    }

    bool touches_unbounded_face(Face_handle face) {
      auto touches_unbounded = [](Ccb_halfedge_circulator edge) {
        auto first = edge;
        do {
          if (edge->twin()->face()->is_unbounded()) return true;
          edge = edge->next();
        } while (edge != first);
        return false;
      };

      if (touches_unbounded(face->outer_ccb())) return true;
      for (auto ccb = face->inner_ccbs_begin(); ccb != face->inner_ccbs_end();
           ++ccb) {
        if (touches_unbounded(*ccb)) return true;
      }
      return false;
    }

    bool has_roof_plane(const FaceInfo& data) {
      return data.segid != 0 && data.plane.c() != 0;
    }

    enum class ElevationPass { step_edges, final_stats };

    void compute_elevations(Arrangement_2& arrangement,
                            const RasterTools::Raster& heightfield,
                            const ElevationProvider& terrain,
                            ElevationPass pass) {
      CGAL::Arr_naive_point_location<Arrangement_2> location(arrangement);
      const auto valid = [&](float z) {
        return std::isfinite(z) && z != heightfield.noDataVal_;
      };
      for (auto face : arrangement.face_handles()) {
        auto& data = face->data();
        if (!data.in_footprint || face->is_unbounded()) continue;
        LinearRing polygon;
        arrangementface_to_polygon(face, polygon);
        const auto pixels = heightfield.rasterise_polygon(polygon, true);
        std::vector<float> heights;
        heights.reserve(pixels.size());
        for (const auto& p : pixels)
          if (valid(p[2])) heights.push_back(p[2]);

        const auto measured = heights.size();
        data.data_coverage =
            pixels.empty() ? 0 : float(measured) / pixels.size();
        // Step merges are weighted by raster area. Final counts report
        // observations.
        data.pixel_count =
            pass == ElevationPass::step_edges ? pixels.size() : measured;

        if (measured == 0) {
          // Sample the plane inside the face when the raster has no
          // observations.
          const auto point =
              arr_face_interior_point(face, location)
                  .value_or(face->outer_ccb()->source()->point());
          const float z = has_roof_plane(data) ? plane_height(data.plane, point)
                                               : heightfield.noDataVal_;
          heights.push_back(valid(z) ? z : terrain.get(point));
        } else if (pass == ElevationPass::step_edges &&
                   measured < pixels.size() && has_roof_plane(data)) {
          for (const auto& p : pixels) {
            if (valid(p[2])) continue;
            const float z = plane_height(data.plane, Point_2(p[0], p[1]));
            if (valid(z)) heights.push_back(z);
          }
        }

        std::sort(heights.begin(), heights.end());
        const auto last = float(heights.size() - 1);
        data.elevation_50p = heights[std::floor(0.5 * last)];
        data.elevation_70p = heights[std::floor(0.7 * last)];
        data.elevation_97p = heights[std::floor(0.97 * last)];
        data.elevation_min = heights.front();
        data.elevation_max = heights.back();
      }
    }

    void clip_roof_faces_to_terrain(
        Arrangement_2& arrangement,
        const ElevationProvider& elevation_provider) {
      std::vector<Segment_2> intersections;
      for (auto face : arrangement.face_handles()) {
        if (face->is_unbounded() || !face->data().in_footprint ||
            !has_roof_plane(face->data())) {
          continue;
        }
        auto face_intersections = elevation_provider.get_intersections(
            face->data().plane, arr_face_polygon(face));
        intersections.insert(intersections.end(), face_intersections.begin(),
                             face_intersections.end());
      }

      Face_data_split_observer observer(arrangement);
      for (const auto& intersection : intersections) {
        CGAL::insert(arrangement, intersection);
      }

      CGAL::Arr_naive_point_location<Arrangement_2> location(arrangement);
      constexpr double elevation_tolerance = 1e-6;
      std::vector<std::pair<Face_handle, bool>> ground_faces;
      for (auto face : arrangement.face_handles()) {
        if (face->is_unbounded() || !face->data().in_footprint ||
            !has_roof_plane(face->data())) {
          continue;
        }
        auto sample = arr_face_interior_point(face, location);
        if (!sample) continue;
        if (plane_height(face->data().plane, *sample) <
            elevation_provider.get(*sample) - elevation_tolerance) {
          ground_faces.emplace_back(face, touches_footprint_boundary(face));
        }
      }
      for (auto [face, touches_boundary] : ground_faces) {
        face->data().in_footprint = false;
        face->data().is_ground = true;
        face->data().is_footprint_hole = !touches_boundary;
      }
    }
  }  // namespace

  class ArrangementDissolver : public ArrangementDissolverInterface {
   public:
    void compute(Arrangement_2& arr, const RasterTools::Raster& heightfield,
                 const ElevationProvider& elevation_provider,
                 ArrangementDissolverConfig cfg) override {
      if (cfg.dissolve_segment_edges) {
        Face_merge_observer obs(arr);
        arr_dissolve_seg_edges(arr);
      }

      clip_roof_faces_to_terrain(arr, elevation_provider);

      if (cfg.dissolve_all_interior) {
        arr_dissolve_fp(arr, true, false);
      }

      if (cfg.dissolve_step_edges) {
        compute_elevations(arr, heightfield, elevation_provider,
                           ElevationPass::step_edges);
        Face_merge_observer obs(arr);
        arr_dissolve_step_edges(arr, cfg.step_height_threshold);
      }

      arr_remove_dangling_edges(arr);

      // remove all lines not inside footprint
      if (cfg.dissolve_outside_footprint) {
        arr_dissolve_fp(arr, false, true);
      }

      arr_remove_redundant_vertices(arr);

      // label different building parts
      arr_label_buildingparts(arr);

      // ensure all holes are marked as such
      auto f_unb = arr.unbounded_face();
      for (auto fh : arr.face_handles()) {
        if (fh != f_unb)
          if (!fh->data().in_footprint && !fh->data().is_footprint_hole) {
            if (!fh->data().is_ground || !touches_unbounded_face(fh)) {
              fh->data().is_footprint_hole = true;
            }
          }
      }

      compute_elevations(arr, heightfield, elevation_provider,
                         ElevationPass::final_stats);
    }

    void compute(Arrangement_2& arr, const RasterTools::Raster& heightfield,
                 float base_elevation,
                 ArrangementDissolverConfig cfg) override {
      auto elevation_provider = createElevationProvider(base_elevation);
      compute(arr, heightfield, *elevation_provider, cfg);
    }
  };

  std::unique_ptr<ArrangementDissolverInterface> createArrangementDissolver() {
    return std::make_unique<ArrangementDissolver>();
  }

}  // namespace roofer::reconstruction
