/**
 * @file aloracle_land.cpp
 * @brief aloracle's land: the height under a point, on the smooth surface.
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Alchemy Viewer Source Code
 * Copyright (C) 2026, Rye <rye@alchemyviewer.org>
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 * $/LicenseInfo$
 */

#include "linden_common.h"

#include "aloracleboundary.h"

#include "llmath.h"

#include "../newview/alterrainsurfacemaps.h"

namespace aloracle
{
    bool readable(const aloracle_land& land)
    {
        return land.heights && land.grids_per_edge >= 2;
    }

    float landHeight(const aloracle_land& land, float width, float x, float y)
    {
        const S32 grids_per_edge = land.grids_per_edge;
        bool has_neighbor[8];
        for (U32 dir = 0; dir < 8; ++dir)
        {
            has_neighbor[dir] = land.neighbors[dir] != nullptr;
        }

        // LLSurface::create's spacing.
        const F32 meters_per_grid = width / ((F32)(grids_per_edge - 1));
        const F32 meters_per_edge = meters_per_grid * (grids_per_edge - 1);

        // LLSurface::resolveHeightRegion with smoothing on, through
        // LLSurface::smoothHeight, whose samples LLSurface::sampleZ reads.
        if (!(x >= 0.f && x <= meters_per_edge && y >= 0.f && y <= meters_per_edge))
        {
            return 0.f;
        }
        const F32 oometerspergrid = 1.f / meters_per_grid;
        const auto sample = [&](S32 gx, S32 gy)
        {
            const U32 dir = ALTerrainSurfaceMaps::resolve(gx, gy, grids_per_edge, has_neighbor);
            const float* owner = dir == MIDDLE ? land.heights : land.neighbors[dir];
            const S32 last = grids_per_edge - 1;
            return owner[llclamp(gx, 0, last) + llclamp(gy, 0, last) * grids_per_edge];
        };
        return ALTerrainSurfaceMaps::smoothHeight(x * oometerspergrid, y * oometerspergrid, sample, nullptr, nullptr);
    }
}

int32_t aloracle_land_height(const aloracle_land* land, float width, float x, float y, float* height)
{
    if (!land || !height || !aloracle::readable(*land))
    {
        return ALORACLE_BAD_ARGUMENT;
    }
    return aloracle::guarded(
        [&]() -> int32_t
        {
            *height = aloracle::landHeight(*land, width, x, y);
            return ALORACLE_OK;
        });
}
