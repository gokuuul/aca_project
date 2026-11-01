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

/**
 * @file
 * RowPress / read-disturbance model, shared by the NDC and Alloy DRAM
 * cache interfaces (R4, R5). ONE model, identical logic for both caches,
 * so the only difference between an ndc16 and an alloy run is the cache's
 * address mapping.
 *
 * Mechanism (RowPress, arXiv:2306.17061; HBM calibration arXiv:2310.14665):
 * keeping an aggressor row open for a long time (tAggON) disturbs the
 * physically adjacent rows (row +/- 1 in the same bank -- stated adjacency
 * assumption). The disturbance per aggressor activation rises with tAggON.
 * We weight each activation by w(tAggON) = 1 / HC_first(tAggON), where
 * HC_first is the activations-to-first-bitflip curve measured on real HBM2
 * chips (Olgun et al., DSN 2024, Fig. 15): about 83689 / 1519 / 376
 * activations at 29 ns / 3.9 us / 35.1 us open time. With that weight, a
 * victim's accumulated disturbance reaches 1.0 after HC_first(tAggON)
 * activations at open time tAggON -- i.e. the first flip lands exactly at
 * the calibrated threshold. We interpolate HC_first on a log-log scale
 * through the three anchors and clamp outside them. These are HBM2 numbers
 * used for an HBM3 model; cite, do not treat as exact.
 *
 * A victim's accumulated disturbance resets when the victim row is itself
 * activated (an access restores its charge). On crossing 1.0 the model
 * asks the owning interface to flip one bit of the victim row's real bytes
 * (through rowStorage), and counts the flip by the field it hit.
 *
 * Inert unless rowpress_enable is set: off => no flips, no behaviour
 * change, byte-for-byte identical stats to a plain run.
 */

#ifndef __MEM_ROW_PRESS_HH__
#define __MEM_ROW_PRESS_HH__

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>

#include "base/types.hh"

namespace gem5
{

namespace memory
{

/** What a flipped bit of a cache row held (for counting by consequence). */
enum class RowPressField { Data, Tag, Valid, Dirty, Other, NUM };

/** Where an injected flip may land (a sensitivity knob, not the natural
 *  rate): the whole row, only the live metadata bits (tag/valid/dirty, the
 *  bits that change cache behaviour), or only data. */
enum class RowPressTarget { All, Metadata, Data };

inline RowPressTarget
rowPressTargetFromString(const std::string &s)
{
    if (s == "metadata")
        return RowPressTarget::Metadata;
    if (s == "data")
        return RowPressTarget::Data;
    return RowPressTarget::All;
}

inline const char *
rowPressFieldName(RowPressField f)
{
    switch (f) {
      case RowPressField::Data: return "data";
      case RowPressField::Tag: return "tag";
      case RowPressField::Valid: return "valid";
      case RowPressField::Dirty: return "dirty";
      default: return "other";
    }
}

class RowPressModel
{
  public:
    /** The owning interface flips one bit of row (gem5 bank, row) in its
     *  real bytes and returns the field that bit held. Given the victim
     *  so the interface can pick a bit; the model counts the result. */
    using Injector =
        std::function<RowPressField(unsigned bank, uint64_t row)>;

    /** @p threshold_scale multiplies HC_first (1.0 = the HBM2 numbers; a
     *  smaller value makes flips appear with fewer activations, for short
     *  windows -- state it in the report). */
    RowPressModel(Injector inject, double threshold_scale, Tick t_ck);

    /** An aggressor row closed after being open @p open_ticks, having
     *  served @p reads column accesses: add disturbance to its neighbours,
     *  and reset its own (it was just accessed). */
    void onRowClose(unsigned bank, uint64_t row, Tick open_ticks,
                    uint32_t reads);

    uint64_t flips() const { return totalFlips; }
    uint64_t flipsOf(RowPressField f) const
    { return fieldFlips[unsigned(f)]; }

    /** HC_first(tAggON) in activations (the calibrated curve), for the
     *  report and tests. */
    static double hcFirst(Tick open_ticks);

  private:
    static uint64_t key(unsigned bank, uint64_t row)
    { return (uint64_t(bank) << 40) | (row & ((uint64_t(1) << 40) - 1)); }

    /** The Nth flip of a row triggers when its accumulated disturbance (in
     *  units of HC_first) reaches HC_N / HC_first. Olgun DSN 2024, Fig. 11
     *  (Rowstripe1): the 2nd/4th/8th/10th flips need 1.19/1.41/1.66/1.76x
     *  HC_first (the rest interpolated); past the 10th we extrapolate with
     *  the last slope. So later flips come far faster than the first -- the
     *  linear "1x per flip" assumption would under-count them. */
    static double flipThreshold(unsigned nth);

    const Injector inject;
    const double thresholdScale;
    /** Per (bank, row): disturbance so far (HC_first units) and flips made,
     *  reset when the row is itself activated. */
    struct Victim { double acc = 0.0; unsigned flips = 0; };
    std::unordered_map<uint64_t, Victim> disturb;
    uint64_t totalFlips = 0;
    uint64_t fieldFlips[unsigned(RowPressField::NUM)] = {0};
};

} // namespace memory
} // namespace gem5

#endif // __MEM_ROW_PRESS_HH__
