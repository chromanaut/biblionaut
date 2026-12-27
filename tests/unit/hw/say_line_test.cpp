#include "esp32/say_line.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "core/frame.h"
#include "core/trace_stream.h"
#include "port_model.h"
#include "stream_fakes.h"
#include "trace_fakes.h"

namespace {

using bn::hw::SayLine;
using bn::test::port::Board;

TEST(SayLine, WritesToTheConsoleBeforeTheDiagnosticStreamStarts) {
  Board().console.clear();
  Board().serial = {};
  EXPECT_TRUE(SayLine("the chip gives revision %02X", 0x65U));
  EXPECT_EQ(Board().console, "the chip gives revision 65\n");
  EXPECT_TRUE(Board().serial.received.empty());
}

TEST(SayLine, SendsOneWholeTextFrameWhileTheDiagnosticStreamRuns) {
  const bn::test::TraceFixture<4> trace;
  Board().console.clear();
  Board().serial = {};
  EXPECT_TRUE(SayLine("the chip gives revision %02X", 0x65U));
  EXPECT_TRUE(SayLine("%s", std::string(300, 'x').c_str()));

  EXPECT_EQ(Board().console, "");
  const std::vector<bn::test::StreamItem> items = bn::test::ParseStream(Board().serial.received);
  ASSERT_EQ(items.size(), 2u);
  EXPECT_TRUE(items[0].isFrame);
  EXPECT_EQ(items[0].type, bn::core::FrameType::kText);
  EXPECT_EQ(items[0].Text(), "the chip gives revision 65");
  EXPECT_EQ(items[1].Text(), std::string(bn::core::kMaxTextLength, 'x'));
}

}  // namespace
