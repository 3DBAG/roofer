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

#pragma once
#include <memory>
#include <optional>
#include <cstdint>
#include <roofer/common/datastructures.hpp>
#include <roofer/io/SpatialReferenceSystem.hpp>
#include <roofer/misc/projHelper.hpp>

namespace roofer::io {
  /** A polygon in the source CRS, before applying a local coordinate offset.
   * Multipart features produce one record per polygon, retaining their FID.
   * Only explicitly requested attributes are read; null values remain null.
   */
  struct PolygonFeature {
    std::int64_t fid = -1;
    std::vector<arr3d> exterior;
    std::vector<std::vector<arr3d>> holes;
    std::unordered_map<std::string, std::optional<std::string>> text_attributes;
    std::unordered_map<std::string, std::optional<double>> numeric_attributes;
    AttributeMapRow attributes;
  };

  struct PolygonPart {
    std::optional<std::string> source_id;
    std::optional<size_t> index;  // Present when a source feature splits.
  };

  struct VectorReaderInterface {
    roofer::misc::projHelperInterface& pjHelper;
    std::optional<roofer::TBox<double>> region_of_interest;
    roofer::TBox<double> layer_extent;

    int layer_id = 0;
    std::string layer_name = "";
    std::string attribute_filter = "";
    // Keep full numeric precision for this field in the local polygon output.
    std::string identifier_attribute;
    bool skip_invalid_polygons = false;
    // Input coordinate units; zero preserves the original input path.
    double polygon_snap_threshold = 0;
    bool skip_unsupported_geometries = false;
    bool strict_layer_name = false;
    // Optional horizontal CRS check; compound vertical components are ignored.
    std::string expected_crs;

    VectorReaderInterface(roofer::misc::projHelperInterface& pjh)
        : pjHelper(pjh){};
    virtual ~VectorReaderInterface() = default;

    virtual void open(const std::string& source) = 0;

    virtual size_t get_feature_count() = 0;

    virtual void get_crs(roofer::io::SpatialReferenceSystemInterface* srs) = 0;

    // If requested, append one part record per emitted polygon.
    virtual void readPolygons(std::vector<LinearRing>&,
                              AttributeVecMap* attributes = nullptr,
                              std::vector<PolygonPart>* parts = nullptr) = 0;

    // Original-coordinate alternative to the local float LinearRing output.
    // Text fields also accept numeric source fields without narrowing their
    // IDs. Attribute fields retain scalar types and nulls; other OGR types
    // use their text representation. All requested fields must exist.
    virtual void readPolygons(
        std::vector<PolygonFeature>& polygons,
        const std::vector<std::string>& text_fields = {},
        const std::vector<std::string>& numeric_fields = {},
        const std::vector<std::string>& attribute_fields = {}) = 0;
  };

  std::unique_ptr<VectorReaderInterface> createVectorReaderOGR(
      roofer::misc::projHelperInterface& pjh);
}  // namespace roofer::io
