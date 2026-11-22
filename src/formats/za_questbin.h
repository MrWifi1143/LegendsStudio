// Z-A's quest lists, ik_event/bin/quest/{main,sub,dlc,momiji}_quest.bin, read and written whole (lossless at the value
// level; the research tool qfb.py's layout, testout/quests/za-native):
//   {0 [Quest {0 id, 1 number u32, 4 f4 u8, 5 work, 6 title label, 7 category u32, 9 msg (the requester's namelist
//     label / the quest's message file), 10 [Reward {0 kind u32 (1 money, 2 item), 1 [params]}],
//     11 opens [Group], 12 [Stage {0 progress u32, 1 outline label, 2 done [Group],
//                                  3 Purpose {0 label, 1 [Marker {0 map, 1 target, 2 when [Group]}]}}]}]}
//   Group {0 [Cond {0 name, 1 op u32, 2 [params], 3 u32, 4 u32}]}
// And the Quest Builder's Z-A native side missions made from them (a quest's own entry, its texts, its client).
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "../core/bytes.h"

namespace ls {

struct ZqCond {
    std::optional<std::string> name;
    std::optional<uint32_t> op, f3, f4;
    std::optional<std::vector<std::string>> params;
};
struct ZqGroup { std::optional<std::vector<ZqCond>> conds; };
using ZqGroups = std::optional<std::vector<ZqGroup>>;
struct ZqMarker { std::optional<std::string> map, target; ZqGroups when; };
struct ZqPurpose { std::optional<std::string> label; std::optional<std::vector<ZqMarker>> markers; };
struct ZqStage {
    std::optional<uint32_t> progress;
    std::optional<std::string> outline;
    ZqGroups done;
    std::optional<ZqPurpose> purpose;
};
struct ZqReward { std::optional<uint32_t> kind; std::optional<std::vector<std::string>> params; };
struct ZqQuest {
    std::optional<std::string> id, work, title, msg;
    std::optional<uint32_t> number, category;
    std::optional<uint8_t> f4;
    std::optional<std::vector<ZqReward>> rewards;
    ZqGroups opens;
    std::optional<std::vector<ZqStage>> stages;
};

bool zq_decode(const Bytes &b, std::vector<ZqQuest> &out, std::string &err);
Bytes zq_encode(const std::vector<ZqQuest> &qs);

}  // namespace ls
