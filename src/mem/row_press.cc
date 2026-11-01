/*
 * Copyright (c) 2026 The Regents of the University of California
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are
 * met: redistributions of source code must retain the above copyright
 * notice, this list of conditions and the following disclaimer;
 * redistributions in binary form must reproduce the above copyright
 * notice, this list of conditions and the following disclaimer in the
 * documentation and/or other materials provided with the distribution;
 * neither the name of the copyright holders nor the names of its
 * contributors may be used to endorse or promote products derived from
 * this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 * A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include "mem/row_press.hh"

#include <cmath>

namespace gem5
{

namespace memory
{

namespace
{

// HC_first anchors from Olgun et al., DSN 2024, Fig. 15 (average over the
// tested HBM2 rows): activations to the first bitflip vs aggressor-on time.
struct Anchor { double ns; double hc; };
const Anchor ANCHORS[] = {
    {29.0, 83689.0},        // tRAS, the shortest standard open time
    {3900.0, 1519.0},       // 1 x tREFI
    {35100.0, 376.0},       // 9 x tREFI, the legal maximum open time
};

} // anonymous namespace

double
RowPressModel::flipThreshold(unsigned nth)
{
    // HC_N / HC_first for the first 10 flips (Olgun DSN 2024, Fig. 11,
    // Rowstripe1; the 3rd/5th/6th/7th/9th linearly interpolated between the
    // reported 1st/2nd/4th/8th/10th points)
    static const double MULT[10] = {
        1.00, 1.19, 1.30, 1.41, 1.47, 1.54, 1.60, 1.66, 1.71, 1.76};
    const unsigned n = sizeof(MULT) / sizeof(MULT[0]);
    if (nth < n)
        return MULT[nth];
    // past the 10th flip: no data; extrapolate with the last slope
    const double slope = MULT[n - 1] - MULT[n - 2];
    return MULT[n - 1] + slope * (nth - (n - 1));
}

double
RowPressModel::hcFirst(Tick open_ticks)
{
    // open_ticks are ps (gem5 Tick); the anchors are in ns
    const double t = open_ticks / 1000.0;
    const int n = sizeof(ANCHORS) / sizeof(ANCHORS[0]);
    if (t <= ANCHORS[0].ns)
        return ANCHORS[0].hc;
    if (t >= ANCHORS[n - 1].ns)
        return ANCHORS[n - 1].hc;
    // piecewise linear in log-log space
    for (int i = 1; i < n; ++i) {
        if (t <= ANCHORS[i].ns) {
            const double lt0 = std::log(ANCHORS[i - 1].ns);
            const double lt1 = std::log(ANCHORS[i].ns);
            const double lh0 = std::log(ANCHORS[i - 1].hc);
            const double lh1 = std::log(ANCHORS[i].hc);
            const double f = (std::log(t) - lt0) / (lt1 - lt0);
            return std::exp(lh0 + f * (lh1 - lh0));
        }
    }
    return ANCHORS[n - 1].hc;
}

RowPressModel::RowPressModel(Injector inj, double threshold_scale, Tick)
    : inject(std::move(inj)), thresholdScale(threshold_scale)
{
}

void
RowPressModel::onRowClose(unsigned bank, uint64_t row, Tick open_ticks,
                          uint32_t /*reads*/)
{
    // this row was just accessed: its own accumulated disturbance is
    // restored (reset on its own activation, R4)
    disturb.erase(key(bank, row));

    // each activation of this aggressor adds disturbance to its physically
    // adjacent neighbours (row +/- 1, same bank), in units of HC_first:
    // w = 1 / (HC_first(tAggON) * scale). The accumulator reaches 1.0 after
    // HC_first activations (the first flip); the Nth flip triggers at
    // HC_N/HC_first (flipThreshold), so later flips come faster, matching
    // the measured curve.
    const double w = 1.0 / (hcFirst(open_ticks) * thresholdScale);
    const uint64_t victims[2] = {row ? row - 1 : row + 2, row + 1};
    for (uint64_t vrow : victims) {
        if (vrow == row)
            continue;
        Victim &v = disturb[key(bank, vrow)];
        v.acc += w;
        while (v.acc >= flipThreshold(v.flips)) {
            RowPressField f = inject(bank, vrow);
            ++v.flips;
            ++totalFlips;
            ++fieldFlips[unsigned(f)];
        }
    }
}

} // namespace memory
} // namespace gem5
