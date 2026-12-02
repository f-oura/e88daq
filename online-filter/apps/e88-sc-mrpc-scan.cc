// Scans a file written by the FileSink (typically the output of the sc-mrpc-pairs filter) for SC and MRPC pairs and writes the
// distributions that separate a time-correlated signal from chance coincidences:
//   <prefix>.dt.csv      MRPC pair time - SC pair time [ns], 0.5 ns bins, every SC pair with every MRPC pair within the range
//   <prefix>.cube.u32    counts of (dt bin of --bin-ns, SC counter, MRPC counter), little-endian uint32, dt bin slowest
//   <prefix>.tot.csv     counts of (dt bin, side sum of the raw ToT of the SC pair), for the shape of the energy loss
//   <prefix>.json        what the arrays hold (axes, counters, files, counts)
// Pairs are made as in the filter (each side-0 leading edge takes the nearest unused side-1 edge within the pair window).
// Times are relative to the heartbeat frame of the time frame. Reads the file only. Depends on neither ROOT nor FairMQ.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "Params.hh"
#include "format/FileReader.hh"
#include "format/Frames.hh"
#include "format/WordStream.hh"

namespace {

struct Pair {
  double time = 0;   // mean time of the two edges
  double diff = 0;   // time(side 0) - time(side 1)
  double tot = 0;    // raw ToT of side 0 + side 1
};
struct Hit {
  double time;
  double tot;
};

constexpr double kFrameNs = 524288.0;

std::int32_t SignedFrameDiff(std::uint32_t frame, std::uint32_t ref) {
  std::int32_t d = static_cast<std::int32_t>((frame - ref) & nda::format::kFrameNumberMask);
  if (d >= static_cast<std::int32_t>((nda::format::kFrameNumberMask + 1) / 2)) d -= static_cast<std::int32_t>(nda::format::kFrameNumberMask + 1);
  return d;
}

void MakePairs(std::vector<Hit>& a, std::vector<Hit>& b, double window, std::vector<Pair>& out) {
  const auto byTime = [](const Hit& x, const Hit& y) { return x.time < y.time; };
  std::sort(a.begin(), a.end(), byTime);
  std::sort(b.begin(), b.end(), byTime);
  std::vector<char> used(b.size(), 0);
  for (const Hit& ha : a) {
    auto it = std::lower_bound(b.begin(), b.end(), ha.time - window, [](const Hit& h, double t) { return h.time < t; });
    int best = -1;
    double bestDt = 0;
    for (; it != b.end() && it->time <= ha.time + window; ++it) {
      const int j = static_cast<int>(it - b.begin());
      const double dt = ha.time - it->time;
      if (!used[j] && (best < 0 || std::fabs(dt) < std::fabs(bestDt))) {
        best = j;
        bestDt = dt;
      }
    }
    if (best < 0) continue;
    used[best] = 1;
    out.push_back(Pair{0.5 * (ha.time + b[best].time), bestDt, ha.tot + b[best].tot});
  }
}

}  // namespace

int main(int argc, char** argv) {
  std::string input, param, prefix;
  double scPair = 50, mrpcPair = 50, range = 200, binNs = 2, lsb = 0.0009765625;
  int b2tt = 43;
  long long maxFrames = -1;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
    if (a == "--input") input = next();
    else if (a == "--param") param = next();
    else if (a == "--output") prefix = next();
    else if (a == "--sc-pair-ns") scPair = std::atof(next().c_str());
    else if (a == "--mrpc-pair-ns") mrpcPair = std::atof(next().c_str());
    else if (a == "--range-ns") range = std::atof(next().c_str());
    else if (a == "--bin-ns") binNs = std::atof(next().c_str());
    else if (a == "--tdc-lsb-ns") lsb = std::atof(next().c_str());
    else if (a == "--max-frames") maxFrames = std::atoll(next().c_str());
    else if (a == "--b2tt-type") b2tt = std::atoi(next().c_str());
    else { std::cerr << "unknown option " << a << "\n"; return 2; }
  }
  if (input.empty() || param.empty() || prefix.empty()) {
    std::cerr << "usage: e88-sc-mrpc-scan --input FILE --param INDEX --output PREFIX [--sc-pair-ns 50] [--mrpc-pair-ns 50]\n"
                 "         [--range-ns 200] [--bin-ns 2] [--tdc-lsb-ns 0.0009765625] [--b2tt-type 43] [--max-frames N]\n";
    return 2;
  }
  std::string error;
  nda::format::FileReader reader;
  if (!reader.Open(input, error)) { std::cerr << error << "\n"; return 1; }
  if (!reader.Info().hasFileSinkHeader) { std::cerr << "no FileSink header\n"; return 1; }
  e88filter::ParamOptions po;
  po.index = param;
  e88filter::Parameters p;
  if (!e88filter::LoadParameters(po, reader.Info().runNumber, p, error)) { std::cerr << error << "\n"; return 1; }
  const auto& def = p.detectors;
  // Counters: every segment of every SC plane with two sides, then every MRPC plane with two sides.
  std::vector<int> firstCounter(def.planes.size(), -1);
  std::vector<std::string> names;
  std::vector<int> group;
  for (int g = 0; g < 2; ++g) {
    const char* det = g == 0 ? "SC" : "MRPC";
    for (std::size_t pi = 0; pi < def.planes.size(); ++pi) {
      const auto& pl = def.planes[pi];
      if (pl.detector != det || pl.nSides != 2) continue;
      firstCounter[pi] = static_cast<int>(names.size());
      for (int s = 0; s < pl.nSegments; ++s) { names.push_back(pl.Label() + ":" + std::to_string(s)); group.push_back(g); }
    }
  }
  const int nCounters = static_cast<int>(names.size());
  int nSc = 0;
  for (int g : group) nSc += g == 0;
  const int nMrpc = nCounters - nSc;
  struct Slot { int counter, side; };
  std::unordered_map<std::uint64_t, Slot> channels;
  for (const auto& c : p.channels.channels) {
    const int first = firstCounter[c.plane];
    if (first < 0 || c.side > 1) continue;
    channels[nda::e88::ChannelMap::Address(c.femId, c.channel)] = Slot{first + c.segment, c.side};
  }
  const int nBin = static_cast<int>(std::lround(2 * range / binNs));
  std::vector<std::uint32_t> cube(static_cast<std::size_t>(nBin) * nSc * nMrpc, 0);
  const int nFine = static_cast<int>(std::lround(2 * range / 0.5));
  std::vector<std::uint64_t> fine(nFine, 0);
  const int kTotBins = 128;
  std::vector<std::uint32_t> tot(static_cast<std::size_t>(nBin) * kTotBins, 0);
  std::uint64_t frames = 0, scPairs = 0, mrpcPairs = 0, combos = 0;

  nda::format::WordStream words;
  if (b2tt >= 0) words.AddRecordType(static_cast<std::uint8_t>(b2tt));
  std::vector<std::vector<Hit>> side0(nCounters), side1(nCounters);
  std::vector<int> touched;
  std::vector<std::uint64_t> buffer;
  std::vector<Pair> sc, mrpc;
  std::vector<std::pair<double, int>> mrpcAt;   // (time, counter) sorted
  std::vector<double> mrpcTot;
  for (;;) {
    if (maxFrames >= 0 && static_cast<long long>(frames) >= maxFrames) break;
    std::size_t size = 0;
    const auto status = reader.Next(buffer, size, error);
    if (status == nda::format::FileReader::Status::kEnd) break;
    if (status != nda::format::FileReader::Status::kFrame) { std::cerr << error << "\n"; return 1; }
    nda::format::TimeFrameView tf;
    if (!nda::format::ParseTimeFrame(reinterpret_cast<const std::uint8_t*>(buffer.data()), size, tf, error)) continue;
    ++frames;
    for (int c : touched) { side0[c].clear(); side1[c].clear(); }
    touched.clear();
    const std::uint32_t tfFrame = tf.header->timeFrameId & nda::format::kFrameNumberMask;
    for (const auto& stf : tf.subFrames) {
      const auto kind = nda::format::KindOfFemType(stf.header->femType);
      if (kind != nda::format::TdcKind::kHighResolution) continue;
      const std::uint32_t fem = stf.header->femId;
      for (const auto& hbf : stf.frames) {
        bool have = false;
        std::uint32_t frame = 0;
        for (std::size_t i = hbf.nWords; i-- > 0;) {
          if (nda::format::HeadOf(hbf.words[i]) == nda::format::kHeartbeat1) {
            frame = nda::format::DecodeHeartbeat1(hbf.words[i]).frameNumber;
            have = true;
            break;
          }
        }
        if (!have) continue;
        const double start = static_cast<double>(SignedFrameDiff(frame, tfFrame)) * kFrameNs;
        words.ForEach(hbf, [&](std::uint64_t w, nda::format::WordRole role, std::size_t) {
          if (role != nda::format::WordRole::kWord || nda::format::HeadOf(w) != nda::format::kLeading) return;
          const auto hit = nda::format::DecodeTdc(w, kind);
          const auto it = channels.find(nda::e88::ChannelMap::Address(fem, static_cast<int>(hit.channel)));
          if (it == channels.end()) return;
          const Slot s = it->second;
          auto& v = s.side == 0 ? side0[s.counter] : side1[s.counter];
          if (side0[s.counter].empty() && side1[s.counter].empty()) touched.push_back(s.counter);
          v.push_back(Hit{start + hit.tdc * lsb, static_cast<double>(hit.tot)});
        });
      }
    }
    sc.clear();
    mrpc.clear();
    std::vector<std::vector<Pair>> scBy, mBy;
    std::vector<int> scCounter, mCounter;
    for (int c : touched) {
      if (side0[c].empty() || side1[c].empty()) continue;
      const std::size_t before = group[c] == 0 ? sc.size() : mrpc.size();
      MakePairs(side0[c], side1[c], group[c] == 0 ? scPair : mrpcPair, group[c] == 0 ? sc : mrpc);
      auto& dst = group[c] == 0 ? scCounter : mCounter;
      const std::size_t after = group[c] == 0 ? sc.size() : mrpc.size();
      for (std::size_t k = before; k < after; ++k) dst.push_back(c);
    }
    scPairs += sc.size();
    mrpcPairs += mrpc.size();
    if (sc.empty() || mrpc.empty()) continue;
    mrpcAt.clear();
    for (std::size_t k = 0; k < mrpc.size(); ++k) mrpcAt.emplace_back(mrpc[k].time, static_cast<int>(k));
    std::sort(mrpcAt.begin(), mrpcAt.end());
    for (std::size_t i = 0; i < sc.size(); ++i) {
      const double lo = sc[i].time - range, hi = sc[i].time + range;
      auto it = std::lower_bound(mrpcAt.begin(), mrpcAt.end(), std::make_pair(lo, -1));
      for (; it != mrpcAt.end() && it->first < hi; ++it) {
        const double dt = it->first - sc[i].time;
        const int bin = static_cast<int>((dt + range) / binNs);
        if (bin < 0 || bin >= nBin) continue;
        const int scIdx = scCounter[i];                       // counters of group 0 come first
        const int mIdx = mCounter[it->second] - nSc;
        ++cube[(static_cast<std::size_t>(bin) * nSc + scIdx) * nMrpc + mIdx];
        const int fb = static_cast<int>((dt + range) / 0.5);
        if (fb >= 0 && fb < nFine) ++fine[fb];
        const int tb = std::min(kTotBins - 1, static_cast<int>(sc[i].tot / 2));
        ++tot[static_cast<std::size_t>(bin) * kTotBins + tb];
        ++combos;
      }
    }
  }
  {
    std::ofstream f(prefix + ".dt.csv");
    f << "dt_ns_low,count\n";
    for (int i = 0; i < nFine; ++i) f << (-range + 0.5 * i) << ',' << fine[i] << '\n';
  }
  {
    std::ofstream f(prefix + ".cube.u32", std::ios::binary);
    f.write(reinterpret_cast<const char*>(cube.data()), static_cast<std::streamsize>(cube.size() * sizeof(std::uint32_t)));
  }
  {
    std::ofstream f(prefix + ".tot.csv");
    f << "dt_bin_low_ns,tot_sum_low_raw,count\n";
    for (int b = 0; b < nBin; ++b)
      for (int t = 0; t < kTotBins; ++t)
        if (tot[static_cast<std::size_t>(b) * kTotBins + t]) f << (-range + binNs * b) << ',' << 2 * t << ',' << tot[static_cast<std::size_t>(b) * kTotBins + t] << '\n';
  }
  std::ofstream j(prefix + ".json");
  j << "{\n  \"input\": \"" << input << "\",\n  \"run\": " << reader.Info().runNumber << ",\n  \"frames\": " << frames
    << ",\n  \"sc_pairs\": " << scPairs << ",\n  \"mrpc_pairs\": " << mrpcPairs << ",\n  \"combinations\": " << combos
    << ",\n  \"range_ns\": " << range << ",\n  \"bin_ns\": " << binNs << ",\n  \"n_dt_bins\": " << nBin << ",\n  \"n_sc\": " << nSc
    << ",\n  \"n_mrpc\": " << nMrpc << ",\n  \"sc_pair_ns\": " << scPair << ",\n  \"mrpc_pair_ns\": " << mrpcPair
    << ",\n  \"tdc_lsb_ns\": " << lsb << ",\n  \"cube_order\": \"dt_bin, sc_counter, mrpc_counter\",\n  \"counters\": [";
  for (int c = 0; c < nCounters; ++c) j << (c ? ", " : "") << '"' << names[c] << '"';
  j << "]\n}\n";
  std::cout << "frames " << frames << " sc_pairs " << scPairs << " mrpc_pairs " << mrpcPairs << " combinations " << combos << "\n";
  return 0;
}
