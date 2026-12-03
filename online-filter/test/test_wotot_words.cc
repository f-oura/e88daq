// The SC and MRPC filter on the words of the HR-TDC firmware without ToT: every edge is its own word (leading 0x0B with a
// ToT field of 0, trailing 0x0D), also where the ToT firmware would have folded the pair into the leading word.
// Detector definition as in test_scmrpc_pairs: SC segment s on ch 2s (up), 2s+1 (down); MRPC segment s on ch 20+2s, 21+2s.
#include <cstdio>
#include <fstream>
#include <string>

#include "Builder.hh"
#include "ScMrpcFilter.hh"

using namespace ndatest;

namespace {

constexpr std::uint32_t kFem = 0xc0000210;
constexpr double kLsb = 1.0 / 1024;
std::uint32_t T(double ns) { return static_cast<std::uint32_t>(ns * 1024); }
std::uint64_t L(std::uint32_t ch, double ns) { return Leading(ch, 0, T(ns)); }  // no ToT: the field is 0
std::uint64_t Tr(std::uint32_t ch, double ns) { return Trailing(ch, T(ns)); }

std::vector<std::uint64_t> Hbf(std::vector<std::uint64_t> w, std::uint32_t frame) {
  w.push_back(Delimiter1(frame));
  w.push_back(Delimiter2(0, 0));
  return w;
}

struct Outcome {
  e88filter::ScMrpcResult judged;
  e88filter::ScMrpcPruneResult pruned;
  std::vector<std::uint64_t> kept;  // words of the output, delimiters excluded
};

Outcome Run(e88filter::ScMrpcFilter& f, const std::vector<std::uint64_t>& words) {
  std::string error;
  const auto tf = BuildTimeFrame(100, {Stf{kFem, ::SubTimeFrame::TDC64H, 0, -1, {Hbf(words, 100)}}});
  const auto* data = reinterpret_cast<const std::uint8_t*>(tf.data());
  nda::format::TimeFrameView view;
  CHECK(nda::format::ParseTimeFrame(data, Bytes(tf), view, error));
  Outcome o;
  o.judged = f.Judge(view);
  std::vector<std::uint8_t> out;
  f.Prune(view, data, out, o.pruned);
  nda::format::TimeFrameView v2;
  CHECK(nda::format::ParseTimeFrame(out.data(), out.size(), v2, error));
  for (const auto& stf : v2.subFrames)
    for (const auto& hbf : stf.frames)
      for (std::size_t i = 0; i < hbf.nWords; ++i) {
        const int head = nda::format::HeadOf(hbf.words[i]);
        if (head == nda::format::kLeading || head == nda::format::kTrailing) o.kept.push_back(hbf.words[i]);
      }
  return o;
}

}  // namespace

int main() {
  std::ofstream("wo_det.txt") << "#! format detector_def v1\nSC 0 0 4 2 LT\nMRPC 0 0 4 2 LT\n";
  {
    std::ofstream m("wo_map.txt");
    m << "#! format channel_map v1\n#! valid_runs 0 999999\n";
    for (int s = 0; s < 4; ++s)
      for (int side = 0; side < 2; ++side) {
        m << "192.0.2.16 " << 2 * s + side << " SC 0 0 " << s << " " << side << " SC-" << s << (side ? "D" : "U") << "\n";
        m << "192.0.2.16 " << 20 + 2 * s + side << " MRPC 0 0 " << s << " " << side << " RPC-" << s << (side ? "D" : "U") << "\n";
      }
  }
  nda::e88::DetectorDef def;
  nda::e88::ChannelMap map;
  std::string error;
  CHECK(nda::e88::ReadDetectorDef("wo_det.txt", def, error));
  CHECK(nda::e88::ReadChannelMap("wo_map.txt", def, map, error));
  e88filter::ScMrpcConfig c;
  c.scPairNs = 50;
  c.mrpcPairNs = 50;
  c.coincidenceLoNs = -50;
  c.coincidenceHiNs = 50;
  c.tdcLsbNs = kLsb;
  e88filter::ScMrpcFilter f;
  CHECK(f.Configure(def, map, c, error));

  // 1. A coincident SC and MRPC pair with every edge as its own word, an unpaired SC up (ch 0) and its trailing edge.
  {
    const auto o = Run(f, {L(0, 500), Tr(0, 520), L(2, 1000), L(3, 1010), Tr(2, 1030), Tr(3, 1040),
                           L(24, 1020), L(25, 1030), Tr(24, 1050), Tr(25, 1060)});
    CHECK(o.judged.pass);
    CHECK_EQ(o.judged.scPairs, 1);
    CHECK_EQ(o.judged.mrpcPairs, 1);
    CHECK_EQ(o.pruned.leadingKept, std::uint64_t{4});
    CHECK_EQ(o.pruned.leadingDropped, std::uint64_t{1});
    CHECK_EQ(o.pruned.trailingKept, std::uint64_t{4});
    CHECK_EQ(o.pruned.trailingDropped, std::uint64_t{1});  // the trailing edge of the dropped ch 0
    CHECK_EQ(o.kept.size(), std::size_t{8});
  }
  // 2. The same pulses as the ToT firmware writes them (ToT in the leading word, trailing edges only where unpaired, none here)
  //    give the same judgement and the same leading edges: the decision uses leading edges only.
  {
    const auto o = Run(f, {Leading(0, 20, T(500)), Leading(2, 30, T(1000)), Leading(3, 30, T(1010)),
                           Leading(24, 30, T(1020)), Leading(25, 30, T(1030))});
    CHECK(o.judged.pass);
    CHECK_EQ(o.pruned.leadingKept, std::uint64_t{4});
    CHECK_EQ(o.pruned.leadingDropped, std::uint64_t{1});
  }
  // 3. A channel whose pulses start with the trailing word (a negative-going pulse while the mezzanine's polarity inversion is not
  //    set): the trailing word is before the leading word. The pair is found from the leading words, but a trailing word with no
  //    leading word before it is dropped, so the first edge of every pulse is lost from the pruned copy. (Judge is not affected.)
  //    With the inversion set the pulse starts with the leading word and case 1 applies.
  {
    const auto o = Run(f, {Tr(2, 990), L(2, 1000), Tr(3, 1000), L(3, 1010), Tr(24, 1010), L(24, 1020), Tr(25, 1020), L(25, 1030)});
    CHECK(o.judged.pass);
    CHECK_EQ(o.pruned.leadingKept, std::uint64_t{4});
    CHECK_EQ(o.pruned.trailingKept, std::uint64_t{0});     // current behaviour: see the README of the filter
    CHECK_EQ(o.pruned.trailingDropped, std::uint64_t{4});
  }
  // 4. A trailing edge whose leading edge is in the previous time frame is dropped.
  {
    const auto o = Run(f, {Tr(2, 100), L(2, 1000), L(3, 1010), Tr(2, 1030), Tr(3, 1040)});
    CHECK_EQ(o.pruned.trailingKept, std::uint64_t{2});
    CHECK_EQ(o.pruned.trailingDropped, std::uint64_t{1});
  }
  // 5. The order of the words of the firmware: the leading edges of a channel, then its trailing edges (not in time order).
  //    Ch 2 has two pulses, the first in a pair with ch 3 (kept), the second alone (dropped): each trailing edge goes with the
  //    leading edge before it in time, not with the last leading word of the channel.
  {
    const auto o = Run(f, {L(2, 1000), L(2, 5000), L(3, 1010), Tr(2, 1030), Tr(2, 5020), Tr(3, 1040)});
    CHECK_EQ(o.pruned.leadingKept, std::uint64_t{2});
    CHECK_EQ(o.pruned.leadingDropped, std::uint64_t{1});
    CHECK_EQ(o.pruned.trailingKept, std::uint64_t{2});
    CHECK_EQ(o.pruned.trailingDropped, std::uint64_t{1});
    CHECK_EQ(o.kept.size(), std::size_t{4});
    // Many pulses of one channel, all in pairs with the other side: every trailing edge is kept.
    std::vector<std::uint64_t> w;
    for (int i = 0; i < 20; ++i) w.push_back(L(2, 1000 + 200 * i));
    for (int i = 0; i < 20; ++i) w.push_back(L(3, 1010 + 200 * i));
    for (int i = 0; i < 20; ++i) w.push_back(Tr(2, 1030 + 200 * i));
    for (int i = 0; i < 20; ++i) w.push_back(Tr(3, 1040 + 200 * i));
    const auto m = Run(f, w);
    CHECK_EQ(m.pruned.leadingKept, std::uint64_t{40});
    CHECK_EQ(m.pruned.trailingKept, std::uint64_t{40});
    CHECK_EQ(m.pruned.trailingDropped, std::uint64_t{0});
  }
  std::printf("test_wotot_words: OK\n");
  return 0;
}
