// Unit test of the removal of unpaired SC and MRPC hits (ScMrpcFilter::Prune and the run with kind sc-mrpc-pairs).
// Detector definition as in test_scmrpc_filter: SC segment s up on ch 2s, down on ch 2s+1; MRPC segment s on ch 20+2s, 21+2s; AC on ch 40.
#include <cstdio>
#include <fstream>
#include <map>
#include <string>

#include "Builder.hh"
#include "ScFilterRun.hh"
#include "ScMrpcFilter.hh"

using namespace ndatest;

namespace {

constexpr std::uint32_t kFem = 0xc0000210;
constexpr double kLsb = 1.0 / 1024;
constexpr std::uint32_t kTicksPerNs = 1024;

std::uint32_t T(double ns) { return static_cast<std::uint32_t>(ns * kTicksPerNs); }
std::uint64_t L(std::uint32_t ch, double ns) { return Leading(ch, 100, T(ns)); }
std::uint64_t Tr(std::uint32_t ch, double ns) { return Trailing(ch, T(ns + 20)); }

std::vector<std::uint64_t> Hbf(std::vector<std::uint64_t> w, std::uint32_t frame) {
  w.push_back(Delimiter1(frame));
  w.push_back(Delimiter2(0, 0));
  return w;
}

// Counts the words of the output per channel and head.
std::map<std::pair<int, int>, int> Words(const std::vector<std::uint8_t>& out, std::uint32_t& stfLen, std::string& error) {
  std::map<std::pair<int, int>, int> n;
  nda::format::TimeFrameView view;
  CHECK(nda::format::ParseTimeFrame(out.data(), out.size(), view, error));
  CHECK_EQ(view.header->length, static_cast<std::uint64_t>(out.size()));
  stfLen = view.subFrames.empty() ? 0 : view.subFrames[0].header->length;
  for (const auto& stf : view.subFrames)
    for (const auto& hbf : stf.frames)
      for (std::size_t i = 0; i < hbf.nWords; ++i) {
        const auto w = hbf.words[i];
        const int head = nda::format::HeadOf(w);
        const int ch = (head == nda::format::kLeading || head == nda::format::kTrailing)
                           ? static_cast<int>(nda::format::DecodeTdc(w, nda::format::TdcKind::kHighResolution).channel)
                           : -1;
        ++n[{head, ch}];
      }
  return n;
}

}  // namespace

int main() {
  std::ofstream("ss_det.txt") << "#! format detector_def v1\nSC 0 0 4 2 LT\nMRPC 0 0 4 2 LT\nAC 0 0 1 1 LT\n";
  {
    std::ofstream m("ss_map.txt");
    m << "#! format channel_map v1\n#! valid_runs 0 999999\n";
    for (int s = 0; s < 4; ++s)
      for (int side = 0; side < 2; ++side) {
        m << "192.0.2.16 " << 2 * s + side << " SC 0 0 " << s << " " << side << " SC-" << s << (side ? "D" : "U") << "\n";
        m << "192.0.2.16 " << 20 + 2 * s + side << " MRPC 0 0 " << s << " " << side << " RPC-" << s << (side ? "D" : "U") << "\n";
      }
    m << "192.0.2.16 40 AC 0 0 0 0 AC0\n";
  }
  nda::e88::DetectorDef def;
  nda::e88::ChannelMap map;
  std::string error;
  CHECK(nda::e88::ReadDetectorDef("ss_det.txt", def, error));
  CHECK(nda::e88::ReadChannelMap("ss_map.txt", def, map, error));
  e88filter::ScMrpcConfig c;
  c.scPairNs = 50;
  c.mrpcPairNs = 50;
  c.coincidenceLoNs = -50;
  c.coincidenceHiNs = 50;
  c.tdcLsbNs = kLsb;
  e88filter::ScMrpcFilter f;
  CHECK(f.Configure(def, map, c, error));

  // Two heartbeat frames. Frame 100: an SC pair (segment 1, ch 2 and 3) and an MRPC pair (segment 2, ch 24 and 25) that
  // coincide, an unpaired SC up (ch 0), an unpaired MRPC down (ch 27), an SC "pair" 60 ns wide (ch 4, 5: no pair), an AC hit
  // (ch 40) and a trailing edge of ch 6 with no leading edge. Frame 101: another SC pair (segment 3) with a lone SC up (ch 0).
  const std::vector<std::uint64_t> h0 = Hbf({Tr(6, 100),
                                             L(0, 500), Tr(0, 500), L(2, 1000), L(3, 1010), Tr(2, 1000), Tr(3, 1010),
                                             L(24, 1020), L(25, 1030), Tr(24, 1020), Tr(25, 1030), L(27, 3000), Tr(27, 3000),
                                             L(4, 4000), L(5, 4060), Tr(4, 4000), Tr(5, 4060), L(40, 700), Tr(40, 700)}, 100);
  const std::vector<std::uint64_t> h1 = Hbf({L(6, 10), L(7, 15), Tr(7, 15), Tr(6, 10), L(0, 900), Tr(0, 900)}, 101);
  const auto tf = BuildTimeFrame(100, {Stf{kFem, ::SubTimeFrame::TDC64H, 0, -1, {h0, h1}}});
  const auto* data = reinterpret_cast<const std::uint8_t*>(tf.data());
  nda::format::TimeFrameView view;
  CHECK(nda::format::ParseTimeFrame(data, Bytes(tf), view, error));
  std::vector<std::uint8_t> out;
  e88filter::ScMrpcPruneResult pr;
  f.Prune(view, data, out, pr);
  std::uint32_t stfLen = 0;
  auto n = Words(out, stfLen, error);
  const auto N = [&](int head, int ch) { return n[{head, ch}]; };
  // Kept: pairs (ch 2, 3, 24, 25 and, in frame 101, ch 6, 7) with their trailing edges; the AC hit; the delimiters.
  for (int ch : {2, 3, 24, 25, 6, 7}) CHECK_EQ(N(nda::format::kLeading, ch), 1);
  for (int ch : {2, 3, 24, 25, 7}) CHECK_EQ(N(nda::format::kTrailing, ch), 1);
  CHECK_EQ(N(nda::format::kTrailing, 6), 1);  // only the trailing edge of the kept leading edge in frame 101
  // Dropped: unpaired ch 0 (twice), 27, 4 and 5 (60 ns apart), with their trailing edges; the orphan trailing edge of ch 6.
  for (int ch : {0, 27, 4, 5}) {
    CHECK_EQ(N(nda::format::kLeading, ch), 0);
    CHECK_EQ(N(nda::format::kTrailing, ch), 0);
  }
  CHECK_EQ(N(nda::format::kLeading, 40), 1);   // other detectors are untouched
  CHECK_EQ(N(nda::format::kTrailing, 40), 1);
  CHECK_EQ(N(nda::format::kHeartbeat1, -1), 2);
  CHECK_EQ(N(nda::format::kHeartbeat2, -1), 2);
  CHECK_EQ(pr.leadingKept, std::uint64_t{6});
  CHECK_EQ(pr.leadingDropped, std::uint64_t{5});
  CHECK_EQ(pr.trailingKept, std::uint64_t{6});
  CHECK_EQ(pr.trailingDropped, std::uint64_t{6});  // 5 with a dropped leading edge + the orphan one
  CHECK(out.size() < Bytes(tf));
  CHECK_EQ(out.size(), Bytes(tf) - 8 * 11);
  CHECK_EQ(stfLen, static_cast<std::uint32_t>(out.size() - view.header->hLength));
  // The output can be pruned again without change (the pairs stay pairs).
  {
    std::vector<std::uint8_t> again, copy = out;
    nda::format::TimeFrameView v2;
    CHECK(nda::format::ParseTimeFrame(copy.data(), copy.size(), v2, error));
    e88filter::ScMrpcPruneResult p2;
    f.Prune(v2, copy.data(), again, p2);
    CHECK(again == out);
    CHECK_EQ(p2.leadingDropped, std::uint64_t{0});
  }
  // Judge on the output gives the same coincidence as on the input.
  CHECK(f.Judge(view).pass);
  {
    nda::format::TimeFrameView v3;
    CHECK(nda::format::ParseTimeFrame(out.data(), out.size(), v3, error));
    const auto a = f.Judge(v3);
    CHECK(a.pass && a.scPairs == 3 - 1 + 0 + 0 && a.mrpcPairs == 1);
  }

  // The run: the coincident time frame is written without the unpaired hits, the prescaled one whole, others not at all.
  std::ofstream("ss_set.txt") << "#! format settings v1\ntdc_lsb_ns 0.0009765625\nsc_pair_window 50\nmrpc_pair_window 50\ne88sw_mrpc -50 50\n";
  e88filter::ScFilterOptions o;
  o.kind = e88filter::FilterKind::kScMrpcPairs;
  o.prescale = 4;
  o.prescaleOffset = 1;
  o.param.detectorDef = "ss_det.txt";
  o.param.channelMap = "ss_map.txt";
  o.param.settings = "ss_set.txt";
  e88filter::ScFilterRun run;
  std::remove("ss.marks.tsv");
  CHECK(run.Begin(o, 20, "ss.marks.tsv", error));
  const auto lone = BuildTimeFrame(100, {Stf{kFem, ::SubTimeFrame::TDC64H, 0, -1, {Hbf({L(0, 500), Tr(0, 500)}, 100)}}});
  int pruned = 0, whole = 0;
  for (int i = 0; i < 8; ++i) {
    const auto& t = i % 4 == 0 ? tf : lone;  // index 0, 4: coincident; index 1, 5: prescaled (offset 1)
    const auto* d = reinterpret_cast<const std::uint8_t*>(t.data());
    if (!run.Process(d, Bytes(t))) continue;
    std::size_t sz = Bytes(t);
    const std::uint8_t* kept = run.Output(d, sz);
    if (i % 4 == 0) {
      ++pruned;
      CHECK(kept != d && sz == out.size());
    } else {
      ++whole;
      CHECK(kept == d && sz == Bytes(t));
    }
  }
  CHECK_EQ(pruned, 2);
  CHECK_EQ(whole, 2);
  CHECK_EQ(run.Counts().prunedFrames, std::uint64_t{2});
  CHECK_EQ(run.Counts().bytesOut, std::uint64_t{2} * out.size() + 2 * Bytes(lone));
  const std::string summary = run.End();
  CHECK(summary.find("\"filter\": \"sc_mrpc_pairs\"") != std::string::npos);
  CHECK(summary.find("\"pruned_leading_dropped\": 10") != std::string::npos);
  std::remove("ss.marks.tsv");
  e88filter::FilterKind k;
  CHECK(e88filter::ParseKind("sc-mrpc-pairs", k) && k == e88filter::FilterKind::kScMrpcPairs);
  CHECK(std::string(e88filter::KindSuffix(k)) == "sc-mrpc-pairs");
  for (const char* x : {"ss_det.txt", "ss_map.txt", "ss_set.txt"}) std::remove(x);
  std::cout << (gFailures ? "test_scmrpc_pairs: FAIL\n" : "test_scmrpc_pairs: PASS\n");
  return gFailures ? 1 : 0;
}
