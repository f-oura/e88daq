// Trigger filter: a time frame passes when the E88 trigger has at least one leading edge in it. The E88 trigger is the
// plane TRIG of module 0 and layer 0 of the detector definition (segment 0: Trigger PS OR A, segment 1: Trigger PS OR B
// in the 2026Nov parameters), so a time frame passes when either of them has a hit. Every front-end module of the time
// frame is read; no time window is applied (an event that is split between two time frames is not seen with the part
// that has no trigger edge). This file depends on neither ROOT nor FairMQ.
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "e88/Params.hh"
#include "format/Frames.hh"
#include "format/WordStream.hh"

namespace e88filter {

struct TriggerConfig {
  int b2ttDataType = -1;      // 6-bit type of B2TT records (their payload words are not read as TDC words); -1: none
  std::vector<int> segments;  // segments of the trigger plane to use; empty: every mapped segment
};

struct TriggerResult {
  bool pass = false;
  std::uint64_t edges = 0;  // leading edges of the trigger channels in the time frame
  int segment = -1;         // lowest segment with an edge
};

class TriggerFilter {
 public:
  // Returns false with `error` when the detector definition has no TRIG plane (module 0, layer 0), a requested
  // segment is not in it, or the channel map has no channel of the segments used.
  bool Configure(const nda::e88::DetectorDef& def, const nda::e88::ChannelMap& map, const TriggerConfig& config,
                 std::string& error);

  TriggerResult Judge(const nda::format::TimeFrameView& tf);

  std::size_t ChannelsUsed() const { return fChannels.size(); }

 private:
  nda::format::WordStream fWords;
  std::unordered_map<std::uint64_t, int> fChannels;  // (femId << 8 | channel) -> segment
};

}  // namespace e88filter
