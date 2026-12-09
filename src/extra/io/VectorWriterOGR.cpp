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

#include <ogrsf_frmts.h>

#include <filesystem>
#include <fstream>
#include <iomanip>
#include <roofer/io/VectorWriter.hpp>
#include <sstream>
#include <unordered_map>
#include <variant>

namespace roofer::io {

  namespace fs = std::filesystem;

  class VectorWriterOGR : public VectorWriterInterface {
    GDALDatasetUniquePtr poDS;

    /// Find and replace a substring with another substring
    inline std::string find_and_replace(std::string str, std::string from,
                                        std::string to) {
      std::size_t start_pos = 0;

      while ((start_pos = str.find(from, start_pos)) != std::string::npos) {
        str.replace(start_pos, from.length(), to);
        start_pos += to.length();
      }

      return str;
    }

    OGRPolygon create_polygon(const LinearRing& lr) {
      OGRPolygon ogrpoly;
      OGRLinearRing ogrring;
      // set exterior ring
      for (auto& g : lr) {
        auto coord_t = pjHelper.coord_transform_rev(g[0], g[1], g[2]);
        ogrring.addPoint(coord_t[0], coord_t[1], coord_t[2]);
      }
      ogrring.closeRings();
      ogrpoly.addRing(&ogrring);

      // set interior rings
      for (auto& iring : lr.interior_rings()) {
        OGRLinearRing ogr_iring;
        for (auto& g : iring) {
          auto coord_t = pjHelper.coord_transform_rev(g[0], g[1], g[2]);
          ogr_iring.addPoint(coord_t[0], coord_t[1], coord_t[2]);
        }
        ogr_iring.closeRings();
        ogrpoly.addRing(&ogr_iring);
      }
      return ogrpoly;
    }

   public:
    using VectorWriterInterface::VectorWriterInterface;

    void writePolygons(const std::string& source,
                       const SpatialReferenceSystemInterface* srs,
                       const std::vector<LinearRing>& polygons,
                       const AttributeVecMap& attributes, size_t begin,
                       size_t end) override {
      std::string connstr = conn_string_;
      std::string gdaldriver = gdaldriver_;
      std::string layername = layername_;

      connstr = source;

      // auto& geom_term = vector_input("geometries");
      GDALDriver* driver;
      driver = GetGDALDriverManager()->GetDriverByName(gdaldriver.c_str());
      if (driver == nullptr) {
        throw(rooferException(gdaldriver + " driver not available"));
      }

      if (gdaldriver != "PostgreSQL") {
        auto fpath = fs::path(connstr);
        if (overwrite_file_) {
          if (fs::exists(fpath)) {
            try {
              fs::remove_all(fpath);
            } catch (const std::exception& e) {
              throw(rooferException(e.what()));
            }
          }
        }
        if (create_directories_) {
          fs::create_directories(fpath.parent_path());
          // spdlog::info("Creating directory {}", connstr);
        }
      }

      GDALDataset* dataSource = nullptr;
      dataSource = (GDALDataset*)GDALOpenEx(
          connstr.c_str(), GDAL_OF_VECTOR | GDAL_OF_UPDATE, NULL, NULL, NULL);
      if (dataSource == nullptr) {
        dataSource =
            driver->Create(connstr.c_str(), 0, 0, 0, GDT_Unknown, NULL);
      }
      if (dataSource == nullptr) {
        throw(rooferException("Starting database connection failed."));
      }
      if (do_transactions_)
        if (dataSource->StartTransaction() != OGRERR_NONE) {
          throw(rooferException("Starting database transaction failed.\n"));
        }

      // spdlog::info("Using driver {}", dataSource->GetDriverName());

      OGRwkbGeometryType wkbType;
      // if (geom_term.is_connected_type(typeid(LinearRing))) {
      wkbType = wkbPolygon25D;
      // } else if (geom_term.is_connected_type(typeid(LineString))) {
      //   wkbType = wkbLineString25D;
      // } else if (geom_term.is_connected_type(typeid(Mesh))) {
      //   wkbType = wkbMultiPolygon25D;
      // } else if
      // (geom_term.is_connected_type(typeid(std::vector<TriangleCollection>))
      // || geom_term.is_connected_type(typeid(MultiTriangleCollection))) {
      //   // Note that in case of a MultiTriangleCollection we actually write
      //   the
      //   // TriangleCollections separately, and not the whole
      //   MultiTriangleCollection
      //   // to a single feature. That's why a MultiPolygon and not an
      //   aggregate of
      //   // multipolygons.
      //   wkbType = wkbMultiPolygon25D;
      // } else if (geom_term.is_connected_type(typeid(std::unordered_map<int,
      // Mesh>))) {
      //   wkbType = wkbMultiPolygon25D;
      // }

      std::unordered_map<std::string, size_t> attr_id_map;
      size_t fcnt(0);

      OGRLayer* layer = nullptr;
      char** lco = nullptr;

      if (gdaldriver == "FileGDB") {
        lco = CSLSetNameValue(lco, "CREATE_MULTIPATCH", "YES");
      }
      if (overwrite_layer_) {  // FileGDB does not support OVERWRITE, and falls
                               // back to OpenFileGDB (no multipatch support)
                               // when appending
        lco = CSLSetNameValue(lco, "OVERWRITE", "YES");
      } else {
        lco = CSLSetNameValue(lco, "OVERWRITE", "NO");
        layer = dataSource->GetLayerByName(
            find_and_replace(layername, "-", "_").c_str());
      }

      // bool supports_list_attributes = gdaldriver != "ESRI Shapefile" &&
      // gdaldriver != "FileGDB";

      if (layer == nullptr) {
        if (srs->is_valid()) {
          OGRSpatialReference oSRS;
          oSRS.SetFromUserInput(srs->export_wkt().c_str());
          layer =
              dataSource->CreateLayer(layername.c_str(), &oSRS, wkbType, lco);
        } else {
          layer =
              dataSource->CreateLayer(layername.c_str(), nullptr, wkbType, lco);
        }
        // oSRS.SetAxisMappingStrategy(OAMS_AUTHORITY_COMPLIANT);

        for (const auto& [name, values] : attributes) {
          const bool boolean = std::holds_alternative<veco1b>(values);
          OGRFieldType type;
          if (boolean) {
            type = OFTInteger;
          } else if (attributes.get_if<float>(name) ||
                     attributes.get_if<double>(name)) {
            type = OFTReal;
          } else if (attributes.get_if<int>(name) ||
                     attributes.get_if<std::int64_t>(name)) {
            type = OFTInteger64;
          } else if (attributes.get_if<std::string>(name)) {
            type = OFTString;
          } else if (attributes.get_if<Date>(name)) {
            type = OFTDate;
          } else if (attributes.get_if<Time>(name)) {
            type = OFTTime;
          } else if (attributes.get_if<DateTime>(name)) {
            type = OFTDateTime;
          } else {
            continue;
          }
          OGRFieldDefn field(name.c_str(), type);
          if (boolean) field.SetSubType(OFSTBoolean);
          if (layer->CreateField(&field) != OGRERR_NONE) {
            throw rooferException("Creating field failed");
          }
          attr_id_map[name] = fcnt++;
        }
      } else {
        // Fields already exist, so we need to map the poly_input("attributes")
        // names to the gdal layer names
        // But: what if layer has a different set of attributes?
        fcnt = layer->GetLayerDefn()->GetFieldCount();
        for (auto& [name, vec] : attributes.get_attributes()) {
          for (int i = 0; i < fcnt; i++) {
            auto fdef = layer->GetLayerDefn()->GetFieldDefn(i);
            if (strcmp(fdef->GetNameRef(), name.c_str()) == 0)
              attr_id_map[name] = i;
          }
        }
      }
      if (do_transactions_)
        if (dataSource->CommitTransaction() != OGRERR_NONE) {
          throw(rooferException("Creating database transaction failed.\n"));
        }
      if (do_transactions_)
        if (dataSource->StartTransaction() != OGRERR_NONE) {
          throw(rooferException("Starting database transaction failed.\n"));
        }

      for (size_t i = begin; i != end; ++i) {
        OGRFeature* poFeature;
        poFeature = OGRFeature::CreateFeature(layer->GetLayerDefn());
        // create a vec of features for the case where we write multiple feature
        // rows (building with multiple parts)
        std::vector<OGRFeature*> poFeatures;
        for (const auto& [name, field] : attr_id_map) {
          const auto value = attributes.value_at(name, i);
          if (std::holds_alternative<std::monostate>(value)) {
            poFeature->SetFieldNull(field);
          } else if (auto val = std::get_if<bool>(&value)) {
            poFeature->SetField(field, *val);
          } else if (auto val = std::get_if<int>(&value)) {
            poFeature->SetField(field, *val);
          } else if (auto val = std::get_if<std::int64_t>(&value)) {
            poFeature->SetField(field, static_cast<GIntBig>(*val));
          } else if (auto val = std::get_if<float>(&value)) {
            poFeature->SetField(field, *val);
          } else if (auto val = std::get_if<double>(&value)) {
            poFeature->SetField(field, *val);
          } else if (auto val = std::get_if<std::string>(&value)) {
            poFeature->SetField(field, val->c_str());
          } else if (auto date = std::get_if<Date>(&value)) {
            poFeature->SetField(field, date->year, date->month, date->day);
          } else if (auto time = std::get_if<Time>(&value)) {
            poFeature->SetField(field, 0, 0, 0, time->hour, time->minute,
                                time->second, time->timeZone);
          } else if (auto dt = std::get_if<DateTime>(&value)) {
            poFeature->SetField(field, dt->date.year, dt->date.month,
                                dt->date.day, dt->time.hour, dt->time.minute,
                                dt->time.second, dt->time.timeZone);
          }
        }

        // Geometry input type handling for the feature
        // Cast the incoming geometry to the appropriate GDAL type. Note that
        // this need to be in line with what is set for wkbType above.
        if (!polygons[i].size()) {
          // set to an empty geometry
          poFeature->SetGeometry(OGRGeometryFactory::createGeometry(wkbType));
        } else {
          // if (geom_term.is_connected_type(typeid(LinearRing))) {
          OGRPolygon ogrpoly = create_polygon(polygons[i]);
          poFeature->SetGeometry(&ogrpoly);
          poFeatures.push_back(poFeature);
          // } else {
          //   std::cerr << "Unsupported type of input geometry " <<
          //   geom_term.get_connected_type().name() << std::endl;
          // }
        }

        for (auto poFeat : poFeatures) {
          if (layer->CreateFeature(poFeat) != OGRERR_NONE) {
            throw(rooferException("Failed to create feature in " + gdaldriver));
          }
          OGRFeature::DestroyFeature(poFeat);
        }

        if (i % transaction_batch_size_ == 0) {
          if (do_transactions_)
            if (dataSource->CommitTransaction() != OGRERR_NONE) {
              throw(
                  rooferException("Committing features to database failed.\n"));
            }
          if (do_transactions_)
            if (dataSource->StartTransaction() != OGRERR_NONE) {
              throw(rooferException("Starting database transaction failed.\n"));
            }
        }
      }

      if (do_transactions_)
        if (dataSource->CommitTransaction() != OGRERR_NONE) {
          throw(rooferException("Committing features to database failed.\n"));
        }

      GDALClose(dataSource);
    }
  };

  std::unique_ptr<VectorWriterInterface> createVectorWriterOGR(
      roofer::misc::projHelperInterface& pjh) {
    return std::make_unique<VectorWriterOGR>(pjh);
  };

}  // namespace roofer::io

//  else if (geom_term.is_connected_type(typeid(LineString))) {
//           OGRLineString ogrlinestring;
//           const LineString &ls = geom_term.get<LineString>(i);
//           for (auto &g : ls) {
//             auto coord_t = pjHelper.coord_transform_rev(g[0], g[1], g[2]);
//             ogrlinestring.addPoint(coord_t[0],
//                                   coord_t[1],
//                                   coord_t[2]);
//           }
//           poFeature->SetGeometry(&ogrlinestring);
//           poFeatures.push_back(poFeature);
//         } else if
//         (geom_term.is_connected_type(typeid(std::vector<TriangleCollection>)))
//         {
//           OGRMultiPolygon ogrmultipoly = OGRMultiPolygon();
//           auto& tcs = geom_term.get<std::vector<TriangleCollection>>(i);

//           for (auto& tc : tcs) {
//             auto poFeature_ = poFeature->Clone();
//             for (auto &triangle : tc) {
//               OGRPolygon ogrpoly = OGRPolygon();
//               OGRLinearRing ring = OGRLinearRing();
//               for (auto &vertex : triangle) {
//                 auto coord_t = pjHelper.coord_transform_rev(vertex[0],
//                 vertex[1], vertex[2]); ring.addPoint(coord_t[0],
//                               coord_t[1],
//                               coord_t[2]);
//               }
//               ring.closeRings();
//               ogrpoly.addRing(&ring);
//               if (ogrmultipoly.addGeometry(&ogrpoly) != OGRERR_NONE) {
//                 printf("couldn't add triangle to MultiSurfaceZ");
//               }
//             }
//             poFeature_->SetGeometry(&ogrmultipoly);
//             poFeatures.push_back(poFeature_);
//           }
//           OGRFeature::DestroyFeature(poFeature);
//         } else if
//         (geom_term.is_connected_type(typeid(MultiTriangleCollection))) {
//           auto&           mtcs = geom_term.get<MultiTriangleCollection>(i);

//           for (size_t j=0; j<mtcs.tri_size(); j++) {
//             const auto& tc = mtcs.tri_at(j);
//             auto poFeature_ = poFeature->Clone();

//             // create an empty multipolygon for this TriangleCollection
//             OGRMultiPolygon ogrmultipoly = OGRMultiPolygon();
//             for (auto& triangle : tc) {
//               OGRPolygon    ogrpoly = OGRPolygon();
//               OGRLinearRing ring    = OGRLinearRing();
//               for (auto& vertex : triangle) {
//                 auto coord_t = pjHelper.coord_transform_rev(vertex[0],
//                 vertex[1], vertex[2]); ring.addPoint(coord_t[0],
//                               coord_t[1],
//                               coord_t[2]);
//               }
//               ring.closeRings();
//               ogrpoly.addRing(&ring);
//               if (ogrmultipoly.addGeometry(&ogrpoly) != OGRERR_NONE) {
//                 printf("couldn't add triangle to MultiPolygonZ");
//               }
//             }
//             poFeature_->SetGeometry(&ogrmultipoly);
//             if (mtcs.has_attributes()) {
//               for (const auto& attr_map : mtcs.attr_at(j)) {
//                 if (attr_map.second.empty())
//                 poFeature_->SetFieldNull(attr_id_map[attr_map.first]); else {
//                   // Since the 'attribute_value' type is a 'variant' and
//                   therefore
//                   // the 'attr_map' AttributeMap is a vector of variants, the
//                   // SetField method does not recognize the data type stored
//                   // within the variant. So it doesn't write the values
//                   unless we
//                   // put the values into an array with an explicit type. I
//                   tried
//                   // passing attr_map.second.data() to SetField but doesn't
//                   work. attribute_value v = attr_map.second[0]; if
//                   (std::holds_alternative<int>(v)) {
//                     std::vector<int> val(attr_map.second.size());
//                     for (size_t h=0; h<attr_map.second.size(); h++) {
//                       val[h] = std::get<int>(attr_map.second[h]);
//                     }
//                     poFeature_->SetField(attr_id_map[attr_map.first],
//                     attr_map.second.size(), val.data());
//                   }
//                   else if (std::holds_alternative<float>(v)) {
//                     std::vector<double> val(attr_map.second.size());
//                     for (size_t h=0; h<attr_map.second.size(); h++) {
//                       val[h] = (double) std::get<float>(attr_map.second[h]);
//                     }
//                     poFeature_->SetField(attr_id_map[attr_map.first],
//                     attr_map.second.size(), val.data());
//                   }
//                   else if (std::holds_alternative<std::string>(v)) {
//                     // FIXME: needs to align the character encoding with the
//                     encoding of the database, otherwise will throw an 'ERROR:
//                     invalid byte sequence for encoding ...'
//   //                  const char* val[attr_map.second.size()];
//   //                  for (size_t h=0; h<attr_map.second.size(); h++) {
//   //                    val[h] =
//   std::get<std::string>(attr_map.second[h]).c_str();
//   //                  }
//   //                  poFeature_->SetField(attr_id_map[attr_map.first],
//   attr_map.second.size(), val);
//                   }
//                   else if (std::holds_alternative<bool>(v)) {
//                     std::vector<int> val(attr_map.second.size());
//                     for (size_t h=0; h<attr_map.second.size(); h++) {
//                       val[h] = std::get<bool>(attr_map.second[h]);
//                     }
//                     poFeature_->SetField(attr_id_map[attr_map.first],
//                     attr_map.second.size(), val.data());
//                   }
//                   else throw(rooferException("Unsupported attribute value
//                   type for: " + attr_map.first));
//                 }
//               }

//               auto bp_id = std::to_string(mtcs.building_part_ids_[j]);
//               poFeature_->SetField(attr_id_map["building_part_id"],
//               bp_id.c_str());
//             }
//             poFeatures.push_back(poFeature_);
//           }
//           OGRFeature::DestroyFeature(poFeature);
//         } else if (geom_term.is_connected_type(typeid(Mesh))) {
//           auto&           mesh         = geom_term.get<Mesh>(i);
//           OGRMultiPolygon ogrmultipoly = OGRMultiPolygon();
//           for (auto& poly : mesh.get_polygons()) {
//             auto ogrpoly = create_polygon(poly);
//             if (ogrmultipoly.addGeometry(&ogrpoly) != OGRERR_NONE) {
//               printf("couldn't add polygon to MultiPolygon");
//             }
//           }
//           poFeature->SetGeometry(&ogrmultipoly);
//           poFeatures.push_back(poFeature);
//         } else if (geom_term.is_connected_type(typeid(std::unordered_map<int,
//         Mesh>))) {
//           const auto& meshes = geom_term.get<std::unordered_map<int,
//           Mesh>>(i);

//           for ( const auto& [mid, mesh] :
//           geom_term.get<std::unordered_map<int, Mesh>>(i) ) {
//             auto poFeature_ = poFeature->Clone();

//             OGRMultiPolygon ogrmultipoly = OGRMultiPolygon();
//             for (auto& poly : mesh.get_polygons()) {
//               auto ogrpoly = create_polygon(poly);
//               if (ogrmultipoly.addGeometry(&ogrpoly) != OGRERR_NONE) {
//                 printf("couldn't add polygon to MultiPolygonZ");
//               }
//             }

// if(supports_list_attributes) {
//               size_t label_size = mesh.get_labels().size();
//               std::vector<int> val(label_size);
//               val = mesh.get_labels();
//               poFeature_->SetField(attr_id_map["labels"], label_size,
//               val.data());
//             }

//             auto bp_id = std::to_string(mid);
//             poFeature_->SetField(attr_id_map["building_part_id"],
//             bp_id.c_str());

//             poFeature_->SetGeometry(&ogrmultipoly);
//             poFeatures.push_back(poFeature_);
//           }
//           OGRFeature::DestroyFeature(poFeature);
//         }
