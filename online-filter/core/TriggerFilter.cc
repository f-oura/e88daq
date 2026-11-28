#include "TriggerFilter.hh"

#include <set>

#include "format/TdcWord.hh"

namespace e88filter {

bool TriggerFilter::Configure(const nda::e88::DetectorDef& def, const nda::e88::ChannelMap& map,
                              const TriggerConfig& config, std::string& error) {
  fWords = nda::format::WordStream{};
  if (config.b2ttDataType >= 0) fWords.AddRecordType(static_cast<std::uint8_t>(config.b2ttDataType));
  int plane = -1;
  for (std::size_t pi = 0; pi < def.planes.size(); ++pi) {
    const auto& p = def.planes[pi];
    if (p.detector == "TRIG" && p.module == 0 && p.layer == 0) plane = static_cast<int>(pi);
  }
  if (plane < 0) {
    error = "the detector definition has no TRIG plane of module 0 and layer 0";
    return false;
  }
  const std::set<int> wanted(config.segments.begin(), config.segments.end());
  for (int s : wanted) {
    if (s < 0 || s >= def.planes[plane].nSegments) {
      error = "trigger segment " + std::to_string(s) + " is not in the TRIG plane";
      return false;
    }
  }
  fChannels.clear();
  for (const auto& c : map.channels) {
    if (c.plane != plane) continue;
    if (!wanted.empty() && !wanted.count(c.segment)) continue;
    fChannels[nda::e88::ChannelMap::Address(c.femId, c.channel)] = c.segment;
  }
  if (fChannels.empty()) {
    error = "the channel map has no channel of the trigger segments used (TRIG module 0, layer 0)";
    return false;
  }
  return true;
}

TriggerResult TriggerFilter::Judge(const nda::format::TimeFrameView& tf) {
  TriggerResult result;
  for (const auto& stf : tf.subFrames) {
    const auto kind = nda::format::KindOfFemType(stf.header->femType);
    if (kind == nda::format::TdcKind::kUnknown) continue;
    const std::uint32_t fem = stf.header->femId;
    for (const auto& hbf : stf.frames) {
      fWords.ForEach(hbf, [&](std::uint64_t w, nda::format::WordRole role, std::size_t) {
        if (role != nda::format::WordRole::kWord || nda::format::HeadOf(w) != nda::format::kLeading) return;
        const auto hit = nda::format::DecodeTdc(w, kind);
        const auto it = fChannels.find(nda::e88::ChannelMap::Address(fem, static_cast<int>(hit.channel)));
        if (it == fChannels.end()) return;
        ++result.edges;
        if (result.segment < 0 || it->second < result.segment) result.segment = it->second;
      });
    }
  }
  result.pass = result.edges > 0;
  return result;
}

}  // namespace e88filter
