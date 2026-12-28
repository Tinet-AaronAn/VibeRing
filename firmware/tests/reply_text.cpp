#include "reply_text.h"
#include <cassert>
#include <vector>

int main() {
  std::vector<std::string> lines;
  reply_text::render(
      "# **任务完成**\r\n\n> ## 结果\n* **[查看报告](https://example.org/a(b))**\n"
      "| 日期 | 总数 |\n|:---|---:|\n| 今天 | 10 |\n--- | ---\n"
      "`a_b_c` 和 file_name_v2\n```sh\n# test **literal**\n```\n"
      "[未结束](地址\n!\r",
      [&](const std::string& line) { lines.push_back(line); });
  const std::vector<std::string> expected = {
      "任务完成", "结果", "- 查看报告", "日期 | 总数", "今天 | 10", "a_b_c 和 file_name_v2",
      "# test **literal**", "[未结束](地址", "!"};
  assert(lines == expected);
}
