// Unit test of the trigger filter and of the run with kind trigger, on time frames built in memory.
// Detector definition: TRIG module 0 layer 0 (2 segments: Trigger PS OR A on ch 6, OR B on ch 7), TRIG module 0 layer 1
// (prescaled triggers, ch 0) and an AC plane (ch 20), all on one front-end module.
#include <cstdio>
#include <fstream>
#include <string>

#include "Builder.hh"
#include "RunSettings.hh"
#include "ScFilterRun.hh"
#include "TriggerFilter.hh"

using namespace ndatest;

namespace {

constexpr std::uint32_t kFem = 0xc0000210;  // 192.0.2.16

void WriteParams(nda::e88::DetectorDef& def, nda::e88::ChannelMap& map, bool withTrig = true) {
  std::ofstream("tt_det.txt") << "#! format detector_def v1\nAC 0 0 1 1 LT\n"
                              << (withTrig ? "TRIG 0 0 2 1 LT\nTRIG 0 1 1 1 LT\n" : "");
  std::ofstream m("tt_map.txt");
  m << "#! format channel_map v1\n#! valid_runs 0 999999\n";
  m << "192.0.2.16 20 AC 0 0 0 0 AC0\n";
  if (withTrig) m << "192.0.2.16 6 TRIG 0 0 0 0 T1\n192.0.2.16 7 TRIG 0 0 1 0 T1-B\n192.0.2.16 0 TRIG 0 1 0 0 TRG-A-PS\n";
  m.close();
  std::string error;
  CHECK(nda::e88::ReadDetectorDef("tt_det.txt", def, error));
  CHECK(nda::e88::ReadChannelMap("tt_map.txt", def, map, error));
}

std::vector<std::uint64_t> Frame(const std::vector<std::uint32_t>& channels, std::uint32_t frameId = 100) {
  std::vector<std::uint64_t> a;
  for (std::uint32_t ch : channels) a.push_back(Leading(ch, 100, 1000 * 1024));
  a.push_back(Delimiter1(frameId));
  a.push_back(Delimiter2(0, 0));
  return BuildTimeFrame(frameId, {Stf{kFem, ::SubTimeFrame::TDC64H, 0, -1, {a}}});
}

e88filter::TriggerResult Judge(e88filter::TriggerFilter& f, const std::vector<std::uint64_t>& tf) {
  nda::format::TimeFrameView view;
  std::string error;
  CHECK(nda::format::ParseTimeFrame(reinterpret_cast<const std::uint8_t*>(tf.data()), Bytes(tf), view, error));
  return f.Judge(view);
}

}  // namespace

int main() {
  nda::e88::DetectorDef def;
  nda::e88::ChannelMap map;
  WriteParams(def, map);
  std::string error;
  e88filter::TriggerFilter f;
  e88filter::TriggerConfig c;
  c.b2ttDataType = 0x2b;
  CHECK(f.Configure(def, map, c, error));
  CHECK_EQ(f.ChannelsUsed(), std::size_t{2});  // T1 and T1-B; the prescaled triggers (layer 1) are not the trigger

  auto r = Judge(f, Frame({6}));
  CHECK(r.pass && r.edges == 1 && r.segment == 0);
  r = Judge(f, Frame({7}));
  CHECK(r.pass && r.edges == 1 && r.segment == 1);
  r = Judge(f, Frame({7, 6, 6}));
  CHECK(r.pass && r.edges == 3 && r.segment == 0);
  CHECK(!Judge(f, Frame({0})).pass);       // a prescaled trigger alone is not the E88 trigger
  CHECK(!Judge(f, Frame({20})).pass);      // AC alone
  CHECK(!Judge(f, Frame({1, 2, 3})).pass);  // channels that are not in the map
  CHECK(!Judge(f, Frame({})).pass);
  CHECK(!Judge(f, Frame({20, 0})).pass);
  CHECK(Judge(f, Frame({20, 6})).pass);
  // The state of the previous time frame does not leak into the next one.
  CHECK(!Judge(f, Frame({20})).pass);
  // A B2TT record (type 0x2b, 3 words) whose payload looks like a leading edge of ch 6: not read as a hit.
  {
    const std::uint64_t header = (std::uint64_t{0x2b} << 58) | (std::uint64_t{3} << 44);
    std::vector<std::uint64_t> a{header, Leading(6, 100, 1000), Leading(6, 100, 2000), Delimiter1(100), Delimiter2(0, 0)};
    const auto tf = BuildTimeFrame(100, {Stf{kFem, ::SubTimeFrame::TDC64H, 0, -1, {a}}});
    CHECK(!Judge(f, tf).pass);
  }
  // Only one segment: OR A only, OR B only.
  {
    e88filter::TriggerFilter g;
    e88filter::TriggerConfig only;
    only.segments = {1};
    CHECK(g.Configure(def, map, only, error));
    CHECK_EQ(g.ChannelsUsed(), std::size_t{1});
    CHECK(!Judge(g, Frame({6})).pass);
    CHECK(Judge(g, Frame({7})).pass);
    only.segments = {2};
    CHECK(!g.Configure(def, map, only, error));  // not in the plane
    CHECK(error.find("segment 2") != std::string::npos);
  }
  // Parameters that do not allow the filter.
  {
    nda::e88::DetectorDef d2;
    nda::e88::ChannelMap m2;
    WriteParams(d2, m2, false);
    e88filter::TriggerFilter g;
    CHECK(!g.Configure(d2, m2, c, error));
    CHECK(error.find("no TRIG plane") != std::string::npos);
    WriteParams(d2, m2, true);
    // A map without the trigger channels: the same detector definition, a map with only AC.
    std::ofstream("tt_map2.txt") << "#! format channel_map v1\n#! valid_runs 0 999999\n192.0.2.16 20 AC 0 0 0 0 AC0\n";
    nda::e88::ChannelMap m3;
    CHECK(nda::e88::ReadChannelMap("tt_map2.txt", d2, m3, error));
    CHECK(!g.Configure(d2, m3, c, error));
    CHECK(error.find("no channel of the trigger") != std::string::npos);
  }

  // A run with kind trigger: the trigger time frames and the prescaled ones are kept, with the reasons in the marks.
  {
    std::ofstream("tt_set.txt") << "#! format settings v1\ntdc_lsb_ns 0.0009765625\nb2tt_data_type 0x2b\n";
    e88filter::ScFilterOptions o;
    o.kind = e88filter::FilterKind::kTrigger;
    o.prescale = 10;
    o.prescaleOffset = 4;
    o.param.detectorDef = "tt_det.txt";
    o.param.channelMap = "tt_map.txt";
    o.param.settings = "tt_set.txt";
    e88filter::ScFilterRun run;
    std::remove("tt.marks.tsv");
    CHECK(run.Begin(o, 20, "tt.marks.tsv", error));
    const auto trig = Frame({6, 7});
    const auto plain = Frame({20});
    const std::vector<std::uint64_t> garbage(4, 0x1234);
    int kept = 0;
    for (int i = 0; i < 30; ++i) {
      const bool isTrigger = i % 3 == 0;
      const auto& tf = i == 7 ? garbage : isTrigger ? trig : plain;
      const bool k = run.Process(reinterpret_cast<const std::uint8_t*>(tf.data()), i == 7 ? 32 : Bytes(tf));
      const bool expected = (isTrigger && i != 7) || i % 10 == 4 || i == 7;  // garbage is kept: it cannot be judged
      CHECK_EQ(k, expected);
      kept += k ? 1 : 0;
    }
    CHECK_EQ(run.Counts().triggerPass, std::uint64_t{10});
    CHECK_EQ(run.Counts().triggerEdges, std::uint64_t{20});
    CHECK_EQ(run.Counts().malformed, std::uint64_t{1});
    CHECK_EQ(run.Counts().scPass, std::uint64_t{0});
    const std::string summary = run.End();
    CHECK(summary.find("\"filter\": \"trigger\"") != std::string::npos);
    CHECK(summary.find("\"trigger_pass\": 10") != std::string::npos);
    CHECK(summary.find("\"trigger_channels\": 2") != std::string::npos);
    CHECK(summary.find("\"prescaled\": 3") != std::string::npos);
    std::ifstream marks("tt.marks.tsv");
    std::string line;
    std::getline(marks, line);
    CHECK(line.find("trigger_edges") != std::string::npos);
    int trigLines = 0, psLines = 0, malformedLines = 0;
    while (std::getline(marks, line)) {
      if (line.find("\ttrigger") != std::string::npos) ++trigLines;  // "trigger" or "trigger,prescale"
      if (line.find("prescale") != std::string::npos) ++psLines;
      if (line.find("malformed") != std::string::npos) ++malformedLines;
    }
    CHECK_EQ(trigLines, 10);  // frame 24 is both a trigger and prescaled: reasons "trigger,prescale"
    CHECK_EQ(psLines, 3);
    CHECK_EQ(malformedLines, 1);
    e88filter::ScFilterRun again;
    CHECK(!again.Begin(o, 20, "tt.marks.tsv", error));  // outputs are never overwritten
    std::remove("tt.marks.tsv");
    // Parameters without the trigger: the run does not begin.
    o.param.channelMap = "tt_map2.txt";
    std::remove("tt2.marks.tsv");
    CHECK(!again.Begin(o, 20, "tt2.marks.tsv", error));
    std::remove("tt2.marks.tsv");
  }
  {  // run settings accept the kind
    e88filter::RunSettings s{"sc", 100};
    std::ofstream("tt_rs.txt") << "kind trigger\nprescale 50\n";
    CHECK(e88filter::ReadRunSettings("tt_rs.txt", s, error));
    CHECK(s.kind == "trigger" && s.prescale == 50);
    std::remove("tt_rs.txt");
  }
  for (const char* f : {"tt_det.txt", "tt_map.txt", "tt_map2.txt", "tt_set.txt"}) std::remove(f);
  std::cout << (gFailures ? "test_trigger_filter: FAIL\n" : "test_trigger_filter: PASS\n");
  return gFailures ? 1 : 0;
}
