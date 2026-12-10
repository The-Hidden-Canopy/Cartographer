#include "authoring_surface_fixture.hpp"

#include <carto/production/authoring_material.hpp>
#include <iostream>
#include <memory>

int main() {
    try {
        using namespace carto;
        constexpr auto semantic = assets::TextureSemantic::base_color;
        constexpr auto color_space = assets::ColorSpace::srgb;
        auto original_pixels = pixels(1, 2, 1, {{0, 0, 0, 255}, {255, 255, 255, 255}});
        auto replacement = pixels(1, 2, 1, {{255, 0, 0, 255}, {255, 0, 0, 255}});
        replacement.record.revision = original_pixels.record.revision.next();
        auto missing = pixels(2, 1, 1, {{0, 255, 0, 255}});
        std::shared_ptr<const production::AuthoringTextureLibrary> frozen;

        {
            production::AuthoringTextureLibrary source;
            auto empty = take(source.snapshot());
            check(empty && empty->resident_bytes() == 0, "empty snapshot must be independent");
            check(!empty->prepare(original_pixels.record, semantic, color_space),
                  "empty snapshot must reject a missing source");
            okay(source.admit(original_pixels.record, original_pixels.encoded));
            const auto source_mips = take(source.prepare(original_pixels.record, semantic, color_space));
            check(source.resident_bytes() == 20, "source fixture must include decoded and mip data");

            frozen = take(source.snapshot());
            check(frozen && frozen->resident_bytes() == 8,
                  "snapshot copies decoded pixels but not derived mip cache");
            check(!frozen->prepare(missing.record, semantic, color_space),
                  "snapshot must reject a missing source");
            const auto frozen_mips = take(frozen->prepare(original_pixels.record, semantic, color_space));
            check(frozen_mips.get() != source_mips.get(), "snapshot must build independent mip storage");
            check(frozen_mips->levels.at(0).pixels == source_mips->levels.at(0).pixels,
                  "snapshot preserves decoded source pixels");

            okay(source.admit(replacement.record, replacement.encoded));
            okay(source.admit(missing.record, missing.encoded));
            check(!source.prepare(original_pixels.record, semantic, color_space),
                  "original record must be stale in the replaced source");
            check(!frozen->prepare(replacement.record, semantic, color_space) &&
                  !frozen->prepare(missing.record, semantic, color_space),
                  "snapshot must reject later source mutations");
            check(take(frozen->prepare(original_pixels.record, semantic, color_space))
                      ->levels.at(0).pixels == source_mips->levels.at(0).pixels,
                  "source replacement must not alter snapshot data");
            auto second = take(source.snapshot());
            check(!second->prepare(original_pixels.record, semantic, color_space) &&
                  bool(second->prepare(replacement.record, semantic, color_space)) &&
                  bool(second->prepare(missing.record, semantic, color_space)),
                  "later snapshots reflect their own admission point");
        }
        check(bool(frozen->prepare(original_pixels.record, semantic, color_space)),
              "snapshot must outlive the original library");
        const auto extra = pixels(3, 1, 1, {{0, 0, 255, 255}});
        const std::array additions{production::AuthoringTextureAdmission{&missing.record, missing.encoded},
            production::AuthoringTextureAdmission{&extra.record, extra.encoded}};
        const auto batch = take(frozen->snapshot(additions));
        check(batch->prepare(missing.record, semantic, color_space) && batch->prepare(extra.record, semantic, color_space),
              "one snapshot can admit all generated maps");
        auto conflicting = additions;
        conflicting[1] = conflicting[0];
        check(!frozen->snapshot(conflicting) && !frozen->prepare(missing.record, semantic, color_space),
              "a duplicate cannot mutate the source library or publish a partial snapshot");
        production::AuthoringTextureLibrary many;
        auto tile = missing.record;
        for (unsigned id = 1; id <= 64; ++id) {
            tile.id = id;
            okay(many.admit(tile, missing.encoded));
        }
        auto filled = take(many.snapshot());
        check(filled->resident_bytes() == 64 * 4 && bool(filled->prepare(tile, semantic, color_space)),
              "all 64 source entries must survive the snapshot");
        tile.id = 65;
        check(!many.admit(tile, missing.encoded) && many.resident_bytes() == 64 * 4,
              "overflow must preserve every admitted source");
        okay(many.admit(replacement.record, replacement.encoded));
        check(many.resident_bytes() == 63 * 4 + 8,
              "a full library still accepts a replacement and accounts its new size");
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
