#include <carto/project/evaluation_sketch_pad.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <numeric>
#include <span>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>

namespace carto::project {
namespace {

const eval::NodeTypeId kType{std::string{kEvaluationSketchPadType}};
const eval::PortId kPort{"recipe"};

template<class Visitor>
void visit_sketch_axis_references(SketchPadRecipe& recipe, SketchRecipeAxis axis, Visitor visit) {
    const bool x = axis == SketchRecipeAxis::x;
    for (auto& corner : recipe.sketch.corners) visit(x ? corner.x_axis : corner.y_axis);
    auto& dimensions = x ? recipe.sketch.x_dimensions : recipe.sketch.y_dimensions;
    for (auto& dimension : dimensions) {
        visit(dimension.anchor);
        visit(dimension.driven);
        if (dimension.midpoint_end) visit(*dimension.midpoint_end);
    }
    const auto span = [&](std::optional<geometry::SketchPadAxisSpan>& value) {
        if (!value) return;
        visit(value->first);
        visit(value->second);
    };
    for (auto& cut : recipe.cuts) {
        std::visit([&](auto& shape) {
            auto& anchor = x ? shape.anchors.x : shape.anchors.y;
            if (anchor) visit(anchor->axis);
        }, cut);
        if (auto* hole = std::get_if<geometry::SketchPadThroughHole>(&cut)) {
            if (x) span(hole->diameter_x_span);
        } else if (auto* pocket = std::get_if<geometry::SketchPadPocket>(&cut)) {
            span(x ? pocket->width_span : pocket->height_span);
        } else {
            auto& slot = std::get<geometry::SketchPadThroughSlot>(cut);
            span(x ? slot.width_span : slot.height_span);
        }
    }
    if (x && recipe.revolve && recipe.revolve->x_anchor) visit(recipe.revolve->x_anchor->axis);
}

core::Result<void> edit_sketch_axis(SketchPadRecipe& draft, SketchRecipeAxis axis, std::size_t index, bool insert) {
    using Result = core::Result<void>;
    const auto refuse = [](std::string message) {
        return Result::failure({core::ErrorCode::invalid_argument, std::move(message)});
    };
    if (axis != SketchRecipeAxis::x && axis != SketchRecipeAxis::y) return refuse("Select a sketch axis.");
    const bool x = axis == SketchRecipeAxis::x;
    const auto& source_axes = x ? draft.sketch.x_axes : draft.sketch.y_axes;
    if (source_axes.size() < 2U || source_axes.size() > 128U || index >= source_axes.size() ||
        draft.sketch.corners.size() > 256U || draft.cuts.size() > geometry::kMaxSketchPadCuts)
        return refuse("The sketch axis edit exceeds the recipe bounds.");
    if (insert && (index == source_axes.size() - 1U || source_axes.size() == 128U))
        return refuse("Insert between two existing axes and keep at most 128 axes.");
    if (!insert && source_axes.size() == 2U) return refuse("Keep at least two axes per coordinate.");

    bool out_of_range = false;
    bool used = false;
    visit_sketch_axis_references(draft, axis, [&](const auto& reference) {
        out_of_range |= reference >= source_axes.size();
        used |= reference == index;
    });
    if (out_of_range) return refuse("Repair the sketch's missing axis references before editing its axis table.");
    if (!insert && used) return refuse("This axis is referenced by the outline, a dimension, a cut, or the revolve.");

    auto candidate = draft;
    auto& axes = x ? candidate.sketch.x_axes : candidate.sketch.y_axes;
    auto& dimensions = x ? candidate.sketch.x_dimensions : candidate.sketch.y_dimensions;
    if (insert) {
        const auto solved = geometry::solve_sketch_axes(axes, dimensions);
        if (!solved) return Result::failure(solved.error());
        const double midpoint = std::midpoint(solved.value()[index], solved.value()[index + 1U]);
        axes.insert(axes.begin() + static_cast<std::ptrdiff_t>(index + 1U), midpoint);
        visit_sketch_axis_references(candidate, axis, [&](auto& reference) {
            if (reference > index) ++reference;
        });
    } else {
        axes.erase(axes.begin() + static_cast<std::ptrdiff_t>(index));
        visit_sketch_axis_references(candidate, axis, [&](auto& reference) {
            if (reference > index) --reference;
        });
    }
    const auto solved = geometry::solve_sketch_axes(axes, dimensions);
    if (!solved) return Result::failure(solved.error());
    draft = std::move(candidate);
    return Result::success();
}

std::string encode(const SketchPadRecipe& recipe) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10)
        << "pad-v1:" << recipe.object.value << ':' << recipe.mesh_asset << ':' << recipe.mesh_digest.hex()
        << ':' << recipe.depth << ':' << static_cast<unsigned>(recipe.generate_uv)
        << ':' << recipe.sketch.x_axes.size() << ':' << recipe.sketch.y_axes.size() << ':' << recipe.sketch.corners.size();
    for (const auto axis : recipe.sketch.x_axes) out << ':' << axis;
    for (const auto axis : recipe.sketch.y_axes) out << ':' << axis;
    for (const auto corner : recipe.sketch.corners) out << ':' << corner.x_axis << ':' << corner.y_axis;
    if (!recipe.cuts.empty()) {
        const bool anchored = std::any_of(recipe.cuts.begin(), recipe.cuts.end(), [](const auto& cut) {
            return std::visit([](const auto& shape) { return shape.anchors.x || shape.anchors.y; }, cut);
        });
        const bool sized = std::any_of(recipe.cuts.begin(), recipe.cuts.end(), [](const auto& cut) {
            if (const auto* pocket = std::get_if<geometry::SketchPadPocket>(&cut)) {
                return pocket->width_span || pocket->height_span;
            }
            const auto* hole = std::get_if<geometry::SketchPadThroughHole>(&cut);
            return hole && hole->diameter_x_span.has_value();
        });
        const bool driven_floor = std::any_of(recipe.cuts.begin(), recipe.cuts.end(), [](const auto& cut) {
            const auto* pocket = std::get_if<geometry::SketchPadPocket>(&cut);
            return pocket && pocket->floor_thickness.has_value();
        });
        const bool lower_entry = std::any_of(recipe.cuts.begin(), recipe.cuts.end(), [](const auto& cut) {
            const auto* pocket = std::get_if<geometry::SketchPadPocket>(&cut);
            return pocket && pocket->entry == geometry::SketchPadPocketEntry::negative_z;
        });
        const bool through_slot = std::any_of(recipe.cuts.begin(), recipe.cuts.end(), [](const auto& cut) {
            return std::holds_alternative<geometry::SketchPadThroughSlot>(cut);
        });
        const bool custom_bore_resolution = std::any_of(recipe.cuts.begin(), recipe.cuts.end(), [](const auto& cut) {
            const auto* hole = std::get_if<geometry::SketchPadThroughHole>(&cut);
            return hole && hole->sides != geometry::kDefaultSketchPadBoreSides;
        });
        const bool round_pocket = std::any_of(recipe.cuts.begin(), recipe.cuts.end(), [](const auto& cut) {
            const auto* pocket = std::get_if<geometry::SketchPadPocket>(&cut);
            return pocket && pocket->shape == geometry::SketchPadPocketShape::circle;
        });
        const bool store_bore_sides = custom_bore_resolution || round_pocket;
        const bool extended = through_slot || store_bore_sides;
        const char* version = ":cuts-v1:";
        if (anchored) version = ":cuts-v2:";
        if (sized) version = ":cuts-v3:";
        if (driven_floor) version = ":cuts-v4:";
        if (lower_entry) version = ":cuts-v5:";
        if (through_slot) version = ":cuts-v6:";
        if (custom_bore_resolution) version = ":cuts-v7:";
        if (round_pocket) version = ":cuts-v8:";
        out << version << recipe.cuts.size();
        const auto encode_anchor = [&](const std::optional<geometry::SketchPadAxisAnchor>& anchor) {
            if (anchor) out << ":axis:" << anchor->axis << ':' << anchor->offset;
            else out << ":fixed";
        };
        const auto encode_span = [&](const std::optional<geometry::SketchPadAxisSpan>& span) {
            if (span) out << ":span:" << span->first << ':' << span->second << ':' << span->offset;
            else out << ":fixed";
        };
        for (const auto& cut : recipe.cuts) {
            if (const auto* pocket = std::get_if<geometry::SketchPadPocket>(&cut)) {
                if (pocket->shape == geometry::SketchPadPocketShape::circle) {
                    out << ":round-pocket:" << pocket->center.x << ':' << pocket->center.y << ':' << pocket->width
                        << ':' << pocket->depth << ':' << pocket->sides;
                } else {
                    out << ":pocket:" << pocket->center.x << ':' << pocket->center.y << ':' << pocket->width
                        << ':' << pocket->height << ':' << pocket->depth;
                }
            } else if (const auto* hole = std::get_if<geometry::SketchPadThroughHole>(&cut)) {
                out << ":hole:" << hole->center.x << ':' << hole->center.y << ':' << hole->diameter;
                if (store_bore_sides) out << ':' << hole->sides;
            } else {
                const auto& slot = std::get<geometry::SketchPadThroughSlot>(cut);
                out << ":slot:" << slot.center.x << ':' << slot.center.y << ':' << slot.width << ':' << slot.height;
            }
            if (anchored || sized || driven_floor || lower_entry || extended) std::visit([&](const auto& shape) {
                encode_anchor(shape.anchors.x);
                encode_anchor(shape.anchors.y);
            }, cut);
            if (sized || driven_floor || lower_entry || extended) {
                if (const auto* pocket = std::get_if<geometry::SketchPadPocket>(&cut)) {
                    encode_span(pocket->width_span);
                    if (pocket->shape != geometry::SketchPadPocketShape::circle) encode_span(pocket->height_span);
                    if (driven_floor || lower_entry || extended) {
                        if (pocket->floor_thickness) out << ":stock:" << *pocket->floor_thickness;
                        else out << ":fixed";
                    }
                    if (lower_entry || extended) {
                        out << (pocket->entry == geometry::SketchPadPocketEntry::negative_z ? ":lower" : ":upper");
                    }
                } else if (const auto* hole = std::get_if<geometry::SketchPadThroughHole>(&cut)) {
                    encode_span(hole->diameter_x_span);
                } else {
                    const auto& slot = std::get<geometry::SketchPadThroughSlot>(cut);
                    encode_span(slot.width_span);
                    encode_span(slot.height_span);
                }
            }
        }
    }
    if (recipe.revolve) {
        const auto& revolve = *recipe.revolve;
        out << (revolve.x_anchor ? ":revolve-v2:" : ":revolve-v1:")
            << revolve.axis_x << ':' << revolve.sweep_degrees << ':' << revolve.segments;
        if (revolve.x_anchor) out << ':' << revolve.x_anchor->axis << ':' << revolve.x_anchor->offset;
    }
    if (!recipe.sketch.x_dimensions.empty() || !recipe.sketch.y_dimensions.empty()) {
        const auto has_midpoint = [](const auto& dimensions) {
            return std::any_of(dimensions.begin(), dimensions.end(),
                [](const auto& dimension) { return dimension.midpoint_end.has_value(); });
        };
        const bool midpoint = has_midpoint(recipe.sketch.x_dimensions) || has_midpoint(recipe.sketch.y_dimensions);
        const auto has_fraction = [](const auto& dimensions) {
            return std::any_of(dimensions.begin(), dimensions.end(),
                [](const auto& dimension) { return dimension.anchor_fraction.has_value(); });
        };
        const bool proportional = has_fraction(recipe.sketch.x_dimensions) || has_fraction(recipe.sketch.y_dimensions);
        out << (proportional ? ":dimensions-v3:" : midpoint ? ":dimensions-v2:" : ":dimensions-v1:")
            << recipe.sketch.x_dimensions.size() << ':' << recipe.sketch.y_dimensions.size();
        const auto encode_dimensions = [&](const auto& dimensions) {
            for (const auto& dimension : dimensions) {
                if (midpoint || proportional) out << (dimension.anchor_fraction ? ":fraction" :
                    dimension.midpoint_end ? ":midpoint" : ":offset");
                out << ':' << dimension.anchor << ':' << dimension.driven << ':' << dimension.offset;
                if (dimension.midpoint_end) out << ':' << *dimension.midpoint_end;
                if (dimension.anchor_fraction) out << ':' << *dimension.anchor_fraction;
            }
        };
        encode_dimensions(recipe.sketch.x_dimensions);
        encode_dimensions(recipe.sketch.y_dimensions);
    }
    return out.str();
}

core::Result<SketchPadRecipe> decode(eval::NodeId node, std::string_view encoded) {
    using Result = core::Result<SketchPadRecipe>;
    const auto invalid = [] {
        return Result::failure({core::ErrorCode::validation_failed, "The sketch pad recipe is malformed or noncanonical."});
    };
    // Include room for both bounded axis tables and their dimension links.
    if (encoded.size() > 32U * 1024U || !encoded.starts_with("pad-v1:")) return invalid();
    std::string fields{encoded};
    std::replace(fields.begin(), fields.end(), ':', ' ');
    std::istringstream in{std::move(fields)};
    in.imbue(std::locale::classic());
    SketchPadRecipe recipe;
    recipe.node = node;
    std::string version, digest;
    unsigned uv = 0U;
    std::size_t xs = 0U, ys = 0U, corners = 0U;
    if (!(in >> version >> recipe.object.value >> recipe.mesh_asset >> digest >> recipe.depth >> uv >> xs >> ys >> corners) ||
        !recipe.object || recipe.mesh_asset == 0U || !std::isfinite(recipe.depth) ||
        recipe.depth < 1.0e-4 || recipe.depth > 1.0e4 || uv > 1U ||
        xs < 2U || xs > 128U || ys < 2U || ys > 128U || corners < 4U || corners > 256U) return invalid();
    auto pin = assets::Sha256Digest::from_hex(digest);
    if (!pin || pin.value().is_zero()) return invalid();
    recipe.mesh_digest = pin.value();
    recipe.generate_uv = uv != 0U;
    recipe.sketch.x_axes.resize(xs);
    recipe.sketch.y_axes.resize(ys);
    recipe.sketch.corners.resize(corners);
    for (auto& axis : recipe.sketch.x_axes) if (!(in >> axis)) return invalid();
    for (auto& axis : recipe.sketch.y_axes) if (!(in >> axis)) return invalid();
    for (auto& corner : recipe.sketch.corners) if (!(in >> corner.x_axis >> corner.y_axis)) return invalid();
    std::string extension;
    in >> extension;
    if (extension == "revolve-v1" || extension == "revolve-v2") {
        geometry::SketchRevolveOptions revolve;
        if (recipe.depth != 1.0 || !(in >> revolve.axis_x >> revolve.sweep_degrees >> revolve.segments)) return invalid();
        if (extension == "revolve-v2") {
            geometry::SketchPadAxisAnchor anchor;
            if (!(in >> anchor.axis >> anchor.offset)) return invalid();
            revolve.x_anchor = anchor;
        }
        recipe.revolve = revolve;
        extension.clear();
        in >> extension;
    } else if (extension == "cuts-v1" || extension == "cuts-v2" || extension == "cuts-v3" || extension == "cuts-v4" ||
               extension == "cuts-v5" || extension == "cuts-v6" || extension == "cuts-v7" || extension == "cuts-v8") {
        const bool anchored = extension != "cuts-v1";
        const bool allow_round_pocket = extension == "cuts-v8";
        const bool store_bore_sides = extension == "cuts-v7" || allow_round_pocket;
        const bool allow_slot = extension == "cuts-v6" || store_bore_sides;
        const bool lower_entry = extension == "cuts-v5" || allow_slot;
        const bool driven_floor = extension == "cuts-v4" || lower_entry;
        const bool sized = extension == "cuts-v3" || driven_floor;
        std::size_t count = 0U;
        if (!(in >> count) || count == 0U || count > geometry::kMaxSketchPadCuts) {
            return invalid();
        }
        recipe.cuts.reserve(count);
        const auto read_anchor = [&](std::optional<geometry::SketchPadAxisAnchor>& target) {
            std::string mode;
            if (!(in >> mode)) return false;
            if (mode == "fixed") return true;
            geometry::SketchPadAxisAnchor anchor;
            if (mode != "axis" || !(in >> anchor.axis >> anchor.offset)) return false;
            target = anchor;
            return true;
        };
        const auto read_span = [&](std::optional<geometry::SketchPadAxisSpan>& target) {
            std::string mode;
            if (!(in >> mode)) return false;
            if (mode == "fixed") return true;
            geometry::SketchPadAxisSpan span;
            if (mode != "span" || !(in >> span.first >> span.second >> span.offset)) return false;
            target = span;
            return true;
        };
        for (std::size_t index = 0U; index < count; ++index) {
            std::string kind;
            core::Vec2d center;
            if (!(in >> kind >> center.x >> center.y)) return invalid();
            if (kind == "round-pocket" && allow_round_pocket) {
                geometry::SketchPadPocket pocket{center};
                pocket.shape = geometry::SketchPadPocketShape::circle;
                if (!(in >> pocket.width >> pocket.depth >> pocket.sides)) return invalid();
                recipe.cuts.emplace_back(pocket);
            } else if (kind == "pocket") {
                geometry::SketchPadPocket pocket{center};
                if (!(in >> pocket.width >> pocket.height >> pocket.depth)) return invalid();
                recipe.cuts.emplace_back(pocket);
            } else if (kind == "hole") {
                geometry::SketchPadThroughHole hole{center};
                if (!(in >> hole.diameter)) return invalid();
                if (store_bore_sides && !(in >> hole.sides)) return invalid();
                recipe.cuts.emplace_back(hole);
            } else if (kind == "slot" && allow_slot) {
                geometry::SketchPadThroughSlot slot{center};
                if (!(in >> slot.width >> slot.height)) return invalid();
                recipe.cuts.emplace_back(slot);
            } else {
                return invalid();
            }
            if (anchored && !std::visit([&](auto& shape) {
                    return read_anchor(shape.anchors.x) && read_anchor(shape.anchors.y);
                }, recipe.cuts.back())) return invalid();
            if (sized) {
                auto& cut = recipe.cuts.back();
                if (auto* pocket = std::get_if<geometry::SketchPadPocket>(&cut)) {
                    if (!read_span(pocket->width_span) ||
                        (pocket->shape != geometry::SketchPadPocketShape::circle && !read_span(pocket->height_span)))
                        return invalid();
                    if (driven_floor) {
                        std::string mode;
                        if (!(in >> mode)) return invalid();
                        if (mode == "stock") {
                            double thickness;
                            if (!(in >> thickness)) return invalid();
                            pocket->floor_thickness = thickness;
                        } else if (mode != "fixed") {
                            return invalid();
                        }
                    }
                    if (lower_entry) {
                        std::string entry;
                        if (!(in >> entry) || (entry != "upper" && entry != "lower")) return invalid();
                        if (entry == "lower") pocket->entry = geometry::SketchPadPocketEntry::negative_z;
                    }
                } else if (auto* hole = std::get_if<geometry::SketchPadThroughHole>(&cut)) {
                    if (!read_span(hole->diameter_x_span)) return invalid();
                } else {
                    auto& slot = std::get<geometry::SketchPadThroughSlot>(cut);
                    if (!read_span(slot.width_span) || !read_span(slot.height_span)) return invalid();
                }
            }
        }
        extension.clear();
        in >> extension;
    }
    if (extension == "dimensions-v1" || extension == "dimensions-v2" || extension == "dimensions-v3") {
        const bool proportional = extension == "dimensions-v3";
        const bool typed = extension != "dimensions-v1";
        std::size_t x_count = 0U, y_count = 0U;
        if (!(in >> x_count >> y_count) || x_count >= xs || y_count >= ys || x_count + y_count == 0U) return invalid();
        const auto read_dimensions = [&](auto& dimensions, std::size_t count) {
            dimensions.resize(count);
            for (auto& dimension : dimensions) {
                std::string mode;
                if (typed && (!(in >> mode) ||
                    (mode != "offset" && mode != "midpoint" && !(proportional && mode == "fraction")))) return false;
                if (!(in >> dimension.anchor >> dimension.driven >> dimension.offset)) return false;
                if (mode == "midpoint" || mode == "fraction") {
                    std::uint32_t second = 0U;
                    if (!(in >> second)) return false;
                    dimension.midpoint_end = second;
                }
                if (mode == "fraction") {
                    double fraction = 0.0;
                    if (!(in >> fraction)) return false;
                    dimension.anchor_fraction = fraction;
                }
            }
            return true;
        };
        if (!read_dimensions(recipe.sketch.x_dimensions, x_count) || !read_dimensions(recipe.sketch.y_dimensions, y_count))
            return invalid();
    } else if (!extension.empty()) {
        return invalid();
    }
    if (encode(recipe) != encoded) return invalid();
    const auto valid = recipe.revolve ? geometry::validate_sketch_revolve(recipe.sketch, *recipe.revolve)
        : geometry::validate_sketch_pad_cuts(recipe.sketch, recipe.depth, recipe.cuts);
    if (!valid) {
        return Result::failure(valid.error().with_context("saved sketch pad recipe"));
    }
    return Result::success(std::move(recipe));
}

bool compatible(const eval::NodeTypeDefinition* type) {
    if (!type || type->ports.size() != 1U) return false;
    const auto* port = type->find_port(kPort);
    return port && port->direction == eval::PortDirection::output && port->value_kind == eval::ValueKind::scalar;
}

} // namespace

core::Result<void> insert_sketch_axis_after(SketchPadRecipe& draft, SketchRecipeAxis axis, std::size_t after) {
    return edit_sketch_axis(draft, axis, after, true);
}

core::Result<void> remove_unused_sketch_axis(SketchPadRecipe& draft, SketchRecipeAxis axis, std::size_t index) {
    return edit_sketch_axis(draft, axis, index, false);
}

core::Result<void> move_sketch_pad_cut(SketchPadRecipe& draft, std::size_t from, std::size_t to) {
    auto& cuts = draft.cuts;
    if (cuts.size() > geometry::kMaxSketchPadCuts || from >= cuts.size() || to >= cuts.size())
        return core::Result<void>::failure({core::ErrorCode::invalid_argument, "The cut to move is missing."});
    const auto source = cuts.begin() + static_cast<std::ptrdiff_t>(from);
    const auto destination = cuts.begin() + static_cast<std::ptrdiff_t>(to);
    if (from < to) std::rotate(source, source + 1, destination + 1);
    else if (from > to) std::rotate(destination, source, source + 1);
    return core::Result<void>::success();
}

assets::Sha256Digest sketch_pad_recipe_digest(const SketchPadRecipe& recipe) {
    const auto encoded = encode(recipe);
    return assets::sha256(std::span{reinterpret_cast<const std::uint8_t*>(encoded.data()), encoded.size()});
}

core::Result<void> detach_and_remove_sketch_axis(SketchPadRecipe& draft, SketchRecipeAxis axis,
                                                std::size_t index) {
    using Result = core::Result<void>;
    const auto refuse = [](std::string message) {
        return Result::failure({core::ErrorCode::invalid_argument, std::move(message)});
    };
    if (axis != SketchRecipeAxis::x && axis != SketchRecipeAxis::y) return refuse("Select a sketch axis.");
    const bool x = axis == SketchRecipeAxis::x;
    const auto& axes = x ? draft.sketch.x_axes : draft.sketch.y_axes;
    const auto& dimensions = x ? draft.sketch.x_dimensions : draft.sketch.y_dimensions;
    if (index >= axes.size()) return refuse("The selected sketch axis is missing.");
    if (draft.sketch.corners.size() > 256U || draft.cuts.size() > geometry::kMaxSketchPadCuts)
        return refuse("The sketch axis edit exceeds the recipe bounds.");
    for (std::size_t i = 0U; i < draft.sketch.corners.size(); ++i) {
        const auto& corner = draft.sketch.corners[i];
        if ((x ? corner.x_axis : corner.y_axis) == index)
            return refuse("Outline corner " + std::to_string(i + 1U) +
                " uses this axis. Choose another axis for that corner before removal.");
    }
    const auto solved = geometry::solve_sketch_axes(axes, dimensions);
    if (!solved) return Result::failure(solved.error());
    auto candidate = draft;
    auto& new_axes = x ? candidate.sketch.x_axes : candidate.sketch.y_axes;
    auto& new_dimensions = x ? candidate.sketch.x_dimensions : candidate.sketch.y_dimensions;
    std::erase_if(new_dimensions, [&](const auto& dimension) {
        if (dimension.driven == index) return true;
        if (dimension.anchor != index && dimension.midpoint_end != index) return false;
        new_axes[dimension.driven] = solved.value()[dimension.driven];
        return true;
    });
    const auto freeze_coordinate = [&](double& fixed, std::optional<geometry::SketchPadAxisAnchor>& anchor) {
        if (!anchor || anchor->axis != index) return Result::success();
        const auto value = geometry::solve_sketch_pad_axis_coordinate(fixed, anchor, solved.value());
        if (!value) return Result::failure(value.error());
        fixed = value.value();
        anchor.reset();
        return Result::success();
    };
    const auto freeze_span = [&](double& fixed, std::optional<geometry::SketchPadAxisSpan>& span) {
        if (!span || (span->first != index && span->second != index)) return Result::success();
        const auto value = geometry::solve_sketch_pad_size(fixed, span, solved.value());
        if (!value) return Result::failure(value.error());
        fixed = value.value();
        span.reset();
        return Result::success();
    };
    for (std::size_t i = 0U; i < candidate.cuts.size(); ++i) {
        auto& cut = candidate.cuts[i];
        const auto frozen = std::visit([&](auto& shape) -> Result {
            auto center = freeze_coordinate(x ? shape.center.x : shape.center.y,
                                            x ? shape.anchors.x : shape.anchors.y);
            if (!center) return center;
            using Shape = std::decay_t<decltype(shape)>;
            if constexpr (std::is_same_v<Shape, geometry::SketchPadThroughHole>) {
                return x ? freeze_span(shape.diameter, shape.diameter_x_span) : Result::success();
            } else {
                return x ? freeze_span(shape.width, shape.width_span) : freeze_span(shape.height, shape.height_span);
            }
        }, cut);
        if (!frozen) {
            return refuse("Pad cut " + std::to_string(i + 1U) + ": " + frozen.error().message);
        }
    }
    if (x && candidate.revolve) {
        if (auto frozen = freeze_coordinate(candidate.revolve->axis_x, candidate.revolve->x_anchor); !frozen)
            return Result::failure(frozen.error());
    }
    if (auto removed = remove_unused_sketch_axis(candidate, axis, index); !removed) return removed;
    const auto after = geometry::solve_sketch_axes(new_axes, new_dimensions);
    if (!after) return Result::failure(after.error());
    for (std::size_t i = 0U; i < after.value().size(); ++i) {
        if (after.value()[i] != solved.value()[i < index ? i : i + 1U])
            return refuse("Removing the axis would change another solved coordinate.");
    }
    const auto valid = candidate.revolve ? geometry::validate_sketch_revolve(candidate.sketch, *candidate.revolve) :
        geometry::validate_sketch_pad_cuts(candidate.sketch, candidate.depth, candidate.cuts);
    if (!valid) return Result::failure(valid.error());
    draft = std::move(candidate);
    return Result::success();
}

core::Result<std::optional<SketchPadRecipe>> find_sketch_pad_recipe(
    const eval::EvaluationGraph& graph, scene::ObjectId object) {
    using Result = core::Result<std::optional<SketchPadRecipe>>;
    if (!object) return Result::failure({core::ErrorCode::invalid_argument, "Select a sketch pad object."});
    const auto snapshot = graph.snapshot();
    if (!snapshot) return Result::failure(snapshot.error());
    const auto prefix = "pad-v1:" + std::to_string(object.value) + ':';
    std::optional<SketchPadRecipe> found;
    for (const auto& node : snapshot.value().nodes) {
        if (node.type != kType || !node.parameters_digest.starts_with(prefix)) continue;
        if (!compatible(graph.find_type(node.type)) ||
            std::any_of(snapshot.value().connections.begin(), snapshot.value().connections.end(),
                [&](const auto& edge) { return edge.output_node == node.id || edge.input_node == node.id; })) {
            return Result::failure({core::ErrorCode::validation_failed, "Sketch pad recipes require an unconnected typed node."});
        }
        auto recipe = decode(node.id, node.parameters_digest);
        if (!recipe) return Result::failure(recipe.error());
        if (found) return Result::failure({core::ErrorCode::validation_failed, "The object has duplicate sketch pad recipes."});
        found = std::move(recipe).value();
    }
    return Result::success(std::move(found));
}

core::Result<eval::NodeId> set_sketch_pad_recipe(eval::EvaluationGraph& graph, const SketchPadRecipe& recipe) {
    using Result = core::Result<eval::NodeId>;
    if (recipe.revolve && !recipe.cuts.empty()) {
        return Result::failure({core::ErrorCode::unsupported, "Pad cuts require a linear pad recipe."});
    }
    const auto prior = find_sketch_pad_recipe(graph, recipe.object);
    if (!prior) return Result::failure(prior.error());
    if ((prior.value() ? prior.value()->node : eval::NodeId{}) != recipe.node) {
        return Result::failure({core::ErrorCode::stale_data, "The sketch pad recipe identity changed."});
    }
    const auto reference = encode(recipe);
    const auto canonical = decode(recipe.node, reference);
    if (!canonical) return Result::failure(canonical.error());
    if (canonical.value().cuts != recipe.cuts)
        return Result::failure({core::ErrorCode::invalid_argument, "The sketch cut contains incompatible shape parameters."});
    if (!recipe.node) {
        const auto* type = graph.find_type(kType);
        if (!type) {
            if (auto registered = graph.register_type({kType,
                {{kPort, eval::PortDirection::output, eval::ValueKind::scalar}}}); !registered) {
                return Result::failure(registered.error());
            }
        } else if (!compatible(type)) {
            return Result::failure({core::ErrorCode::validation_failed, "The project has an incompatible sketch pad recipe type."});
        }
        return graph.create_node(kType, reference);
    }
    const auto bytes = graph.serialize();
    if (!bytes) return Result::failure(bytes.error());
    const auto* data = reinterpret_cast<const std::uint8_t*>(bytes.value().data());
    const auto digest = assets::sha256(std::span{data, bytes.value().size()});
    const std::array edits{eval::GraphParameterEdit{recipe.node, reference}};
    if (auto edited = graph.replace_node_parameters(digest.hex(), edits); !edited) return Result::failure(edited.error());
    return Result::success(recipe.node);
}

} // namespace carto::project
