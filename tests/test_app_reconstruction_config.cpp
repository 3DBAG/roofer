#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "config.hpp"

#include <filesystem>
#include <fstream>

namespace {
  class TemporaryConfig {
   public:
    explicit TemporaryConfig(std::string_view contents)
        : path_(std::filesystem::temp_directory_path() /
                "roofer-nested-reconstruction-test.toml") {
      std::ofstream stream(path_);
      stream << contents;
    }

    ~TemporaryConfig() {
      std::error_code error;
      std::filesystem::remove(path_, error);
    }

    [[nodiscard]] std::string string() const { return path_.string(); }

   private:
    std::filesystem::path path_;
  };
}  // namespace

TEST_CASE("nested reconstruction TOML overrides deprecated root aliases") {
  TemporaryConfig file(R"(
complexity-factor = 0.1
plane-detect-k = 7
plane-detect-normal-angle = 0.6
unit-scale = 0.3048
lod11-fallback-time = 1234

[reconstruction]
clip-terrain = false

[reconstruction.plane-detector]
plane-neighbour-count = 23
normal-angle-threshold = 30

[reconstruction.arrangement-optimiser]
complexity-factor = 0.7
graph-cut-impl = 2

[reconstruction.arrangement-extruder]
snap-tolerance = 0.002
)");

  RooferConfigHandler handler;
  handler._config_path = file.string();
  handler.parse_config_file();

  CHECK(handler.cfg_.reconstruction.clip_terrain == false);
  CHECK(handler.cfg_.reconstruction.plane_detector.plane_neighbour_count == 23);
  CHECK(handler.cfg_.reconstruction.arrangement_optimiser.complexity_factor ==
        0.7F);
  CHECK(handler.cfg_.reconstruction.arrangement_optimiser.graph_cut_impl == 2);
  CHECK(handler.cfg_.unit_scale == Catch::Approx(0.3048F));
  CHECK(handler.cfg_.reconstruction.plane_detector.normal_angle_threshold ==
        30.0F);
  CHECK(handler.cfg_.reconstruction.arrangement_extruder.snap_tolerance ==
        0.002F);
  CHECK(handler._deprecated_lod11_fallback_time == 1234);
  CHECK(handler.cfg_.reconstruction.plane_detector.max_plane_count == 900);
}

TEST_CASE("legacy normal dot-product threshold is converted to degrees") {
  TemporaryConfig file("plane-detect-normal-angle = 0.6\n");

  RooferConfigHandler handler;
  handler._config_path = file.string();
  handler.parse_config_file();

  CHECK(handler.cfg_.reconstruction.plane_detector.normal_angle_threshold ==
        Catch::Approx(53.130102F));
}

TEST_CASE("crop and output metre parameters scale to input units") {
  RooferConfig cfg;
  cfg.unit_scale = 0.3048F;  // feet

  CHECK(cfg.metres_to_input_units(0.5F) == Catch::Approx(1.64041996F));
  CHECK(cfg.square_metres_to_input_units(69000.0F) ==
        Catch::Approx(742709.82F));
  CHECK(cfg.points_per_square_metre_to_input_units(20.0F) ==
        Catch::Approx(1.8580608F));
}

TEST_CASE("global unit-scale is accepted as a CLI parameter") {
  const char* argv[] = {"roofer", "--unit-scale", "0.3048"};
  CLIArgs arguments(static_cast<int>(std::size(argv)), argv);
  RooferConfigHandler handler;
  handler.cfg_.source_footprints = "footprints.gpkg";
  handler.cfg_.output_path = "output";
  handler.input_pointclouds_.emplace_back();

  handler.parse_cli_second_pass(arguments);

  CHECK(handler.cfg_.unit_scale == Catch::Approx(0.3048F));
  CHECK(arguments.args.empty());
}

TEST_CASE("underpass attribute selection accepts TOML arrays and CLI names") {
  TemporaryConfig file(R"(
[input]
underpass-source = "underpasses.gpkg"
underpass-attributes = ["name", "height"]
[output.attributes]
has_underpass = "contains_passage"
)");
  RooferConfigHandler handler;
  handler._config_path = file.string();
  handler.parse_config_file();
  CHECK(handler.cfg_.underpass_attributes ==
        std::vector<std::string>{"name", "height"});
  CHECK(handler.cfg_.a_has_underpass == "contains_passage");
  handler.cfg_.id_attribute = "id";
  handler.cfg_.source_footprints = "footprints.gpkg";
  handler.cfg_.output_path = "output";
  handler.input_pointclouds_.emplace_back();
  const char* argv[] = {"roofer", "--underpass-attributes", "name,count,open"};
  CLIArgs arguments(static_cast<int>(std::size(argv)), argv);
  handler.parse_cli_second_pass(arguments);
  CHECK(handler.cfg_.underpass_attributes ==
        std::vector<std::string>{"name", "count", "open"});
  CHECK(arguments.args.empty());
}

TEST_CASE("wall surface attribute default and reserved names") {
  RooferConfigHandler handler;
  CHECK(handler.cfg_.a_on_footprint_edge == "rf_on_footprint_edge");
  for (const auto* name : {"type", "parent", "children"}) {
    handler.cfg_.a_on_footprint_edge = name;
    CHECK_THROWS_WITH(handler.validate(),
                      Catch::Matchers::ContainsSubstring(
                          "reserved CityJSON semantic member"));
  }
}

TEST_CASE("invalid underpass attribute options fail with actionable errors") {
  for (const auto* value : {"42", "[\"name\", 42]"}) {
    TemporaryConfig file(std::string("[input]\nunderpass-attributes = ") +
                         value);
    RooferConfigHandler handler;
    handler._config_path = file.string();
    CHECK_THROWS_WITH(
        handler.parse_config_file(),
        Catch::Matchers::ContainsSubstring("input.underpass-attributes"));
  }
  RooferConfigHandler handler;
  handler.cfg_.underpass_attributes = {"name"};
  CHECK_THROWS_WITH(handler.validate(), Catch::Matchers::ContainsSubstring(
                                            "requires underpass-source"));
  handler.cfg_.underpass_source = "source.gpkg";
  handler.cfg_.id_attribute = "id";
  handler.cfg_.underpass_attributes = {""};
  CHECK_THROWS_WITH(handler.validate(), Catch::Matchers::ContainsSubstring(
                                            "nonempty attribute names"));
}

TEST_CASE("sectioned app configuration overrides deprecated root keys") {
  TemporaryConfig file(R"(
polygon-source = "legacy.gpkg"
unit-scale = 1.0
cellsize = 1.0
output-directory = "legacy-output"
pointclouds = [{ name = "legacy", source = ["legacy.laz"] }]

[output-attributes]
success = "legacy_success"

[input]
polygon-source = "canonical.gpkg"
unit-scale = 0.3048
pointclouds = [{ name = "canonical", source = ["canonical.laz"], quality = 2 }]

[crop]
cellsize = 0.25

[output]
output-directory = "canonical-output"
tilesize = [64, 32]

[output.attributes]
success = "canonical_success"
)");

  RooferConfigHandler handler;
  handler._skip_pc_check = true;
  handler._config_path = file.string();
  handler.parse_config_file();

  CHECK(handler.cfg_.source_footprints == "canonical.gpkg");
  CHECK(handler.cfg_.unit_scale == Catch::Approx(0.3048F));
  CHECK(handler.cfg_.cellsize == Catch::Approx(0.25F));
  CHECK(handler.cfg_.output_path == "canonical-output");
  CHECK(handler.cfg_.tilesize == roofer::arr2f{64.0F, 32.0F});
  CHECK(handler.cfg_.a_success == "canonical_success");
  REQUIRE(handler.input_pointclouds_.size() == 1);
  CHECK(handler.input_pointclouds_.front().name == "canonical");
  CHECK(handler.input_pointclouds_.front().quality == 2);
}

TEST_CASE("sectioned app configuration errors contain complete dotted paths") {
  SECTION("input value") {
    TemporaryConfig file("[input]\npolygon-source = 42\n");
    RooferConfigHandler handler;
    handler._config_path = file.string();
    CHECK_THROWS_WITH(
        handler.parse_config_file(),
        Catch::Matchers::ContainsSubstring("input.polygon-source"));
  }

  SECTION("pointcloud value") {
    TemporaryConfig file(R"(
[[input.pointclouds]]
source = ["input.laz"]
quality = "high"
)");
    RooferConfigHandler handler;
    handler._skip_pc_check = true;
    handler._config_path = file.string();
    CHECK_THROWS_WITH(
        handler.parse_config_file(),
        Catch::Matchers::ContainsSubstring("input.pointclouds.quality"));
  }

  SECTION("crop parameter") {
    TemporaryConfig file("[crop]\ncellsize = \"small\"\n");
    RooferConfigHandler handler;
    handler._config_path = file.string();
    CHECK_THROWS_WITH(handler.parse_config_file(),
                      Catch::Matchers::ContainsSubstring("crop.cellsize"));
  }

  SECTION("output array parameter") {
    TemporaryConfig file("[output]\ntilesize = \"large\"\n");
    RooferConfigHandler handler;
    handler._config_path = file.string();
    CHECK_THROWS_WITH(handler.parse_config_file(),
                      Catch::Matchers::ContainsSubstring("output.tilesize"));
  }

  SECTION("output attribute") {
    TemporaryConfig file("[output.attributes]\nsuccess = false\n");
    RooferConfigHandler handler;
    handler._config_path = file.string();
    CHECK_THROWS_WITH(
        handler.parse_config_file(),
        Catch::Matchers::ContainsSubstring("output.attributes.success"));
  }

  SECTION("non-finite number") {
    TemporaryConfig file("[output]\ntilesize = [nan, 1000]\n");
    RooferConfigHandler handler;
    handler._config_path = file.string();
    CHECK_THROWS_WITH(handler.parse_config_file(),
                      Catch::Matchers::ContainsSubstring("output.tilesize"));
  }
}

TEST_CASE("TOML syntax errors retain parser diagnostics") {
  TemporaryConfig file("[input\nunit-scale = 1\n");
  RooferConfigHandler handler;
  handler._config_path = file.string();

  try {
    handler.parse_config_file();
    FAIL("Expected malformed TOML to be rejected");
  } catch (const std::exception& error) {
    CHECK_THAT(error.what(),
               Catch::Matchers::ContainsSubstring("Failed to parse TOML"));
    CHECK_THAT(error.what(),
               Catch::Matchers::ContainsSubstring("error occurred at"));
    CHECK_THAT(error.what(), Catch::Matchers::ContainsSubstring(file.string()));
  }
}

TEST_CASE("nested reconstruction TOML errors contain complete dotted paths") {
  SECTION("unknown field") {
    TemporaryConfig file(R"(
[reconstruction.arrangement-snapper]
unknown-setting = true
)");
    RooferConfigHandler handler;
    handler._config_path = file.string();
    CHECK_THROWS_WITH(
        handler.parse_config_file(),
        Catch::Matchers::ContainsSubstring(
            "reconstruction.arrangement-snapper.unknown-setting"));
  }

  SECTION("validation") {
    TemporaryConfig file(R"(
[reconstruction.arrangement-optimiser]
complexity-factor = 1.1
)");
    RooferConfigHandler handler;
    handler._config_path = file.string();
    CHECK_THROWS_WITH(
        handler.parse_config_file(),
        Catch::Matchers::ContainsSubstring(
            "reconstruction.arrangement-optimiser.complexity-factor"));
  }

  SECTION("out-of-range integer") {
    TemporaryConfig file(R"(
[reconstruction.plane-detector]
plane-neighbour-count = 2147483648
)");
    RooferConfigHandler handler;
    handler._config_path = file.string();
    CHECK_THROWS_WITH(
        handler.parse_config_file(),
        Catch::Matchers::ContainsSubstring(
            "reconstruction.plane-detector.plane-neighbour-count"));
  }

  SECTION("unsupported graph-cut backend") {
    TemporaryConfig file(R"(
[reconstruction.arrangement-optimiser]
graph-cut-impl = 3
)");
    RooferConfigHandler handler;
    handler._config_path = file.string();
    CHECK_THROWS_WITH(
        handler.parse_config_file(),
        Catch::Matchers::ContainsSubstring(
            "reconstruction.arrangement-optimiser.graph-cut-impl"));
  }

  SECTION("out-of-range integer in pair") {
    TemporaryConfig file(R"(
[reconstruction.line-detector]
min-point-count-range = [5, 2147483648]
)");
    RooferConfigHandler handler;
    handler._config_path = file.string();
    CHECK_THROWS_WITH(
        handler.parse_config_file(),
        Catch::Matchers::ContainsSubstring(
            "reconstruction.line-detector.min-point-count-range"));
  }
}

TEST_CASE("legacy reconstruction aliases reuse field metadata") {
  RooferConfigHandler handler;
  using Optimiser = roofer::reconstruction::ArrangementOptimiserConfig;
  const auto field = roofer::config::field_for(&Optimiser::complexity_factor);
  auto* alias = handler.param_index_.at("complexity-factor");

  CHECK(alias->description() == field.description);

  handler.cfg_.reconstruction.arrangement_optimiser.complexity_factor = 1.1F;
  REQUIRE(field.validator);
  CHECK(alias->validate() == field.validator(1.1F));
}

TEST_CASE("legacy warning destinations include exact nested subsections") {
  const auto complexity =
      legacy_reconstruction_destination("complexity-factor");
  REQUIRE(complexity);
  CHECK(complexity->section == "reconstruction.arrangement-optimiser");
  CHECK(complexity->nested_key == "complexity-factor");
  CHECK_FALSE(complexity->cli_deprecated);

  const auto plane_count =
      legacy_reconstruction_destination("lod11-fallback-planes");
  REQUIRE(plane_count);
  CHECK(plane_count->section == "reconstruction.plane-detector");
  CHECK(plane_count->nested_key == "max-plane-count");
  CHECK(plane_count->cli_deprecated);

  for (const std::string_view stable_cli_option :
       {"lod12", "lod13", "lod22", "clip-terrain", "complexity-factor"}) {
    const auto destination =
        legacy_reconstruction_destination(stable_cli_option);
    REQUIRE(destination);
    CHECK_FALSE(destination->cli_deprecated);
  }

  const auto removed_time =
      legacy_reconstruction_destination("lod11-fallback-time");
  REQUIRE(removed_time);
  CHECK(removed_time->section == "reconstruction.plane-detector");
  CHECK(removed_time->nested_key == "max-plane-count");
  CHECK(removed_time->cli_deprecated);
  CHECK(removed_time->ignored);

  const auto root_only =
      legacy_reconstruction_destination("plane-detect-normal-angle");
  REQUIRE(root_only);
  CHECK_FALSE(root_only->cli_supported);

  RooferConfigHandler handler;
  CHECK_FALSE(handler.param_index_.contains("plane-detect-normal-angle"));
  CHECK(handler.root_only_reconstruction_alias_index_.contains(
      "plane-detect-normal-angle"));
}

TEST_CASE("public reconstruction CLI flags remain supported") {
  const char* argv[] = {"roofer",     "--lod12",
                        "--no-lod22", "--complexity-factor",
                        "0.4",        "--no-clip-terrain"};
  CLIArgs arguments(static_cast<int>(std::size(argv)), argv);
  RooferConfigHandler handler;
  handler.cfg_.source_footprints = "footprints.gpkg";
  handler.cfg_.output_path = "output";
  handler.input_pointclouds_.emplace_back();

  handler.parse_cli_second_pass(arguments);

  CHECK(handler.cfg_.reconstruction.lod12);
  CHECK_FALSE(handler.cfg_.reconstruction.lod22);
  CHECK(handler.cfg_.reconstruction.arrangement_optimiser.complexity_factor ==
        0.4F);
  CHECK_FALSE(handler.cfg_.reconstruction.clip_terrain);
  CHECK(arguments.args.empty());
}

TEST_CASE("CLI numeric parameters require complete finite values") {
  SECTION("trailing characters") {
    const char* argv[] = {"roofer", "--cellsize", "0.5m"};
    CLIArgs arguments(static_cast<int>(std::size(argv)), argv);
    RooferConfigHandler handler;
    handler.cfg_.source_footprints = "footprints.gpkg";
    handler.cfg_.output_path = "output";
    handler.input_pointclouds_.emplace_back();

    CHECK_THROWS_WITH(
        handler.parse_cli_second_pass(arguments),
        Catch::Matchers::ContainsSubstring("Invalid numeric value: 0.5m"));
  }

  SECTION("non-finite value") {
    const char* argv[] = {"roofer", "--cellsize", "inf"};
    CLIArgs arguments(static_cast<int>(std::size(argv)), argv);
    RooferConfigHandler handler;
    handler.cfg_.source_footprints = "footprints.gpkg";
    handler.cfg_.output_path = "output";
    handler.input_pointclouds_.emplace_back();

    CHECK_THROWS_WITH(
        handler.parse_cli_second_pass(arguments),
        Catch::Matchers::ContainsSubstring("Numeric value must be finite"));
  }
}

TEST_CASE("CLI negation is limited to boolean parameters") {
  const char* argv[] = {"roofer", "--no-cellsize"};
  CLIArgs arguments(static_cast<int>(std::size(argv)), argv);
  RooferConfigHandler handler;
  handler.cfg_.source_footprints = "footprints.gpkg";
  handler.cfg_.output_path = "output";
  handler.input_pointclouds_.emplace_back();

  CHECK_THROWS_WITH(
      handler.parse_cli_second_pass(arguments),
      Catch::Matchers::ContainsSubstring("cannot negate non-boolean"));
}

TEST_CASE("general CLI parameter validators are applied") {
  const char* argv[] = {"roofer", "--trace-interval", "0"};
  CLIArgs arguments(static_cast<int>(std::size(argv)), argv);
  RooferConfigHandler handler;
  handler.parse_cli_first_pass(arguments);

  CHECK_THROWS_WITH(
      handler.validate(),
      Catch::Matchers::ContainsSubstring("General parameter trace-interval"));
}

TEST_CASE("configuration paths are checked during the CLI first pass") {
  const auto missing = (std::filesystem::temp_directory_path() /
                        "roofer-config-that-does-not-exist.toml")
                           .string();
  const char* argv[] = {"roofer", "--config", missing.c_str()};
  CLIArgs arguments(static_cast<int>(std::size(argv)), argv);
  RooferConfigHandler handler;

  CHECK_THROWS_WITH(handler.parse_cli_first_pass(arguments),
                    Catch::Matchers::ContainsSubstring("does not exist"));
}

TEST_CASE("removed fallback time option is accepted and ignored") {
  const char* argv[] = {"roofer", "--lod11-fallback-time", "1234"};
  CLIArgs arguments(static_cast<int>(std::size(argv)), argv);
  RooferConfigHandler handler;
  handler.cfg_.source_footprints = "footprints.gpkg";
  handler.cfg_.output_path = "output";
  handler.input_pointclouds_.emplace_back();

  handler.parse_cli_second_pass(arguments);

  CHECK(handler._deprecated_lod11_fallback_time == 1234);
  CHECK(handler.cfg_.reconstruction.plane_detector.max_plane_count == 900);
  CHECK(arguments.args.empty());
}

TEST_CASE("underpass input and roof margin are read from sectioned TOML") {
  TemporaryConfig file(R"(
[input]
underpass-source = "passages.gpkg"
underpass-source-layer = "passages"
underpass-id-attribute = "bid"
underpass-height-attribute = "ceiling"
underpass-default-height = 4.0
[reconstruction.arrangement-extruder]
underpass-roof-margin = 0.05
underpass-min-height = 2.5
)");
  RooferConfigHandler handler;
  handler._config_path = file.string();
  handler.parse_config_file();
  CHECK(handler.cfg_.reconstruction.arrangement_extruder.underpass_min_height ==
        Catch::Approx(2.5F));
  CHECK(handler.cfg_.underpass_source == "passages.gpkg");
  CHECK(handler.cfg_.underpass_layer == "passages");
  CHECK(handler.cfg_.underpass_id_attribute == "bid");
  CHECK(handler.cfg_.underpass_height_attribute == "ceiling");
  CHECK(handler.cfg_.underpass_default_height == Catch::Approx(4.0F));
  CHECK(
      handler.cfg_.reconstruction.arrangement_extruder.underpass_roof_margin ==
      Catch::Approx(0.05F));
}

TEST_CASE(
    "input polygon snapping is disabled by default and configurable in "
    "metres") {
  RooferConfigHandler handler;
  CHECK(handler.cfg_.polygon_snap_threshold == 0);
  TemporaryConfig file(
      "[input]\npolygon-snap-threshold = 0.001\nunit-scale = 0.3048\n");
  handler._config_path = file.string();
  handler.parse_config_file();
  CHECK(handler.cfg_.polygon_snap_threshold == Catch::Approx(0.001));
  CHECK(
      handler.cfg_.metres_to_input_units(handler.cfg_.polygon_snap_threshold) ==
      Catch::Approx(0.001 / 0.3048));
  handler.cfg_.source_footprints = "footprints.gpkg";
  handler.cfg_.output_path = "output";
  handler.input_pointclouds_.emplace_back();
  const char* argv[] = {"roofer", "--polygon-snap-threshold", "0"};
  CLIArgs args(static_cast<int>(std::size(argv)), argv);
  handler.parse_cli_second_pass(args);
  CHECK(handler.cfg_.polygon_snap_threshold == 0);
  CHECK(args.args.empty());
}
TEST_CASE("invalid input polygon snap thresholds report the input key") {
  for (const char* value : {"-0.001", "inf", "nan"}) {
    TemporaryConfig file(std::string("[input]\npolygon-snap-threshold = ") +
                         value + "\n");
    RooferConfigHandler handler;
    handler._config_path = file.string();
    CHECK_THROWS_WITH(
        ([&] {
          handler.parse_config_file();
          handler.validate();
        }()),
        Catch::Matchers::ContainsSubstring("polygon-snap-threshold"));
  }
}
