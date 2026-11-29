#include "ScMrpcFilter.hh"

#include <algorithm>
#include <cmath>

#include "format/TdcWord.hh"

namespace e88filter {

namespace {

constexpr double kFrameNs = 65536 * 8.0;  // one heartbeat frame

long SignedFrameDiff(std::uint32_t frame, std::uint32_t reference) {
  long d = static_cast<long>(nda::format::FrameDistance(reference, frame));
  if (d >= (1L << 23)) d -= (1L << 24);
  return d;
}

// Two-ended pairs as in the online analyzer: each side-0 edge takes the nearest unused side-1 edge within `window`.
// Appends the mean time of every pair to `means`. Both inputs are sorted by this function.
void MakePairs(std::vector<double>& a, std::vector<double>& b, double window, std::vector<double>& means) {
  std::sort(a.begin(), a.end());
  std::sort(b.begin(), b.end());
  std::vector<char> used(b.size(), 0);
  for (double ta : a) {
    auto it = std::lower_bound(b.begin(), b.end(), ta - window);
    int best = -1;
    double bestDt = 0;
    for (; it != b.end() && *it <= ta + window; ++it) {
      const int j = static_cast<int>(it - b.begin());
      const double dt = ta - *it;
      if (!used[j] && (best < 0 || std::fabs(dt) < std::fabs(bestDt))) {
        best = j;
        bestDt = dt;
      }
    }
    if (best < 0) continue;
    used[best] = 1;
    means.push_back(0.5 * (ta + b[best]));
  }
}

}  // namespace

bool ScMrpcFilter::Configure(const nda::e88::DetectorDef& def, const nda::e88::ChannelMap& map,
                             const ScMrpcConfig& config, std::string& error) {
  if (!(config.scPairNs > 0) || !(config.mrpcPairNs > 0)) {
    error = "the SC and MRPC pair windows must be positive";
    return false;
  }
  if (!(config.tdcLsbNs > 0)) {
    error = "the TDC LSB must be positive";
    return false;
  }
  if (config.coincidenceLoNs > config.coincidenceHiNs) {
    error = "the SC-MRPC coincidence window has its low edge above its high edge";
    return false;
  }
  fConfig = config;
  fWords = nda::format::WordStream{};
  if (config.b2ttDataType >= 0) fWords.AddRecordType(static_cast<std::uint8_t>(config.b2ttDataType));
  // Counters: every segment of every SC plane with two sides, then every segment of every MRPC plane with two sides.
  std::vector<int> firstCounter(def.planes.size(), -1);
  fCounterGroup.clear();
  for (int group = 0; group < 2; ++group) {
    const char* detector = group == 0 ? "SC" : "MRPC";
    for (std::size_t pi = 0; pi < def.planes.size(); ++pi) {
      const auto& p = def.planes[pi];
      if (p.detector != detector || p.nSides != 2) continue;
      firstCounter[pi] = static_cast<int>(fCounterGroup.size());
      for (int s = 0; s < p.nSegments; ++s) fCounterGroup.push_back(group);
    }
  }
  fScCounters = static_cast<std::size_t>(std::count(fCounterGroup.begin(), fCounterGroup.end(), 0));
  fMrpcCounters = fCounterGroup.size() - fScCounters;
  if (fScCounters == 0) {
    error = "the detector definition has no SC plane with two sides";
    return false;
  }
  if (fMrpcCounters == 0) {
    error = "the detector definition has no MRPC plane with two sides";
    return false;
  }
  fChannels.clear();
  std::size_t scChannels = 0, mrpcChannels = 0;
  for (const auto& c : map.channels) {
    const int first = firstCounter[c.plane];
    if (first < 0 || c.side > 1) continue;
    const int counter = first + c.segment;
    fChannels[nda::e88::ChannelMap::Address(c.femId, c.channel)] = Slot{counter, c.side};
    (fCounterGroup[counter] == 0 ? scChannels : mrpcChannels)++;
  }
  if (scChannels == 0) {
    error = "the channel map has no channel of the SC planes used";
    return false;
  }
  if (mrpcChannels == 0) {
    error = "the channel map has no channel of the MRPC planes used";
    return false;
  }
  for (auto& side : fTimes) side.assign(fCounterGroup.size(), {});
  fTouched.clear();
  return true;
}

ScMrpcResult ScMrpcFilter::Judge(const nda::format::TimeFrameView& tf) {
  ScMrpcResult result;
  for (int c : fTouched) {
    fTimes[0][c].clear();
    fTimes[1][c].clear();
  }
  fTouched.clear();
  const std::uint32_t tfFrame = tf.header->timeFrameId & nda::format::kFrameNumberMask;
  for (const auto& stf : tf.subFrames) {
    const auto kind = nda::format::KindOfFemType(stf.header->femType);
    if (kind != nda::format::TdcKind::kHighResolution) continue;  // SC and MRPC are read by HR-TDC
    const std::uint32_t fem = stf.header->femId;
    for (const auto& hbf : stf.frames) {
      bool haveFrame = false;
      std::uint32_t frame = 0;
      for (std::size_t i = hbf.nWords; i-- > 0;) {
        if (nda::format::HeadOf(hbf.words[i]) == nda::format::kHeartbeat1) {
          frame = nda::format::DecodeHeartbeat1(hbf.words[i]).frameNumber;
          haveFrame = true;
          break;
        }
      }
      if (!haveFrame) continue;
      const double frameStart = static_cast<double>(SignedFrameDiff(frame, tfFrame)) * kFrameNs;
      fWords.ForEach(hbf, [&](std::uint64_t w, nda::format::WordRole role, std::size_t) {
        if (role != nda::format::WordRole::kWord || nda::format::HeadOf(w) != nda::format::kLeading) return;
        const auto hit = nda::format::DecodeTdc(w, kind);
        const auto it = fChannels.find(nda::e88::ChannelMap::Address(fem, static_cast<int>(hit.channel)));
        if (it == fChannels.end()) return;
        const Slot& s = it->second;
        auto& mine = fTimes[s.side][s.counter];
        if (fTimes[0][s.counter].empty() && fTimes[1][s.counter].empty()) fTouched.push_back(s.counter);
        mine.push_back(frameStart + hit.tdc * fConfig.tdcLsbNs);
        ++result.leading;
      });
    }
  }
  std::vector<double> sc, mrpc;
  for (int c : fTouched) {
    auto& a = fTimes[0][c];
    auto& b = fTimes[1][c];
    if (a.empty() || b.empty()) continue;
    if (fCounterGroup[c] == 0) MakePairs(a, b, fConfig.scPairNs, sc);
    else MakePairs(a, b, fConfig.mrpcPairNs, mrpc);
  }
  result.scPairs = static_cast<int>(sc.size());
  result.mrpcPairs = static_cast<int>(mrpc.size());
  if (sc.empty() || mrpc.empty()) return result;
  std::sort(sc.begin(), sc.end());
  for (double m : mrpc) {
    // t(MRPC) - t(SC) in [lo, hi]  <=>  t(SC) in [t(MRPC) - hi, t(MRPC) - lo]
    const auto it = std::lower_bound(sc.begin(), sc.end(), m - fConfig.coincidenceHiNs);
    if (it != sc.end() && *it <= m - fConfig.coincidenceLoNs) ++result.coincidences;
  }
  result.pass = result.coincidences > 0;
  return result;
}

}  // namespace e88filter
