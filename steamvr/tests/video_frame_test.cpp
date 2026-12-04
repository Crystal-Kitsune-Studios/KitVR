#include "../../quest/app/src/main/cpp/video_frame.h"
#include "../../quest/app/src/main/cpp/video_reorder.h"

#include <cstdint>
#include <vector>

int main() {
    kitvr::VideoHeader header{};
    header.flags = kitvr::kFlagKeyframe | kitvr::kFlagLastSlice;
    header.sliceCount = 1;
    header.frameId = 42;
    header.poseTimestampUs = 1234;
    header.packetCount = 2;
    header.payloadLen = 1;
    const uint8_t first[] = {7};
    const uint8_t second[] = {9};

    kitvr::VideoFrame frame(header);
    header.packetIdx = 1;
    if (frame.add(header, second) != kitvr::VideoFrame::Result::Incomplete) return 1;
    if (frame.add(header, second) != kitvr::VideoFrame::Result::Incomplete) return 2;
    header.packetIdx = 0;
    if (frame.add(header, first) != kitvr::VideoFrame::Result::Complete ||
        frame.assemble() != std::vector<uint8_t>({7, 9})) return 3;

    kitvr::VideoFrame mismatchedPose(header);
    if (mismatchedPose.add(header, first) != kitvr::VideoFrame::Result::Incomplete) return 4;
    header.packetIdx = 1;
    ++header.poseTimestampUs;
    if (mismatchedPose.add(header, second) != kitvr::VideoFrame::Result::Invalid) return 5;
    --header.poseTimestampUs;
    if (mismatchedPose.add(header, second) != kitvr::VideoFrame::Result::Invalid) return 6;

    kitvr::VideoFrame mismatchedKey(header);
    header.flags &= ~kitvr::kFlagKeyframe;
    if (mismatchedKey.add(header, second) != kitvr::VideoFrame::Result::Invalid) return 7;

    header.flags |= kitvr::kFlagKeyframe;
    kitvr::VideoFrame conflictingDuplicate(header);
    if (conflictingDuplicate.add(header, second) != kitvr::VideoFrame::Result::Incomplete) return 8;
    if (conflictingDuplicate.add(header, first) != kitvr::VideoFrame::Result::Invalid) return 9;
    kitvr::VideoFrame mismatchedCount(header);
    ++header.packetCount;
    if (mismatchedCount.add(header, second) != kitvr::VideoFrame::Result::Invalid) return 10;

    kitvr::VideoReorder reorder;
    std::vector<int64_t> events;
    auto complete = [&](kitvr::VideoFrame& value) { events.push_back(value.id); };
    auto loss = [&](bool invalid) { events.push_back(invalid ? -2 : -1); };
    kitvr::VideoHeader packet{};
    packet.flags = kitvr::kFlagKeyframe | kitvr::kFlagLastSlice;
    packet.sliceCount = 1;
    packet.packetCount = 2;
    packet.payloadLen = 1;
    packet.frameId = 100;
    reorder.push(packet, first, 1000, complete, loss);
    packet.frameId = 101;
    reorder.push(packet, first, 1100, complete, loss);
    packet.packetIdx = 1;
    reorder.push(packet, second, 1200, complete, loss);
    if (!events.empty()) return 11;
    packet.frameId = 100;
    reorder.push(packet, second, 1300, complete, loss);
    if (events != std::vector<int64_t>({100, 101})) return 12;

    reorder.reset();
    events.clear();
    packet.packetIdx = 0;
    packet.frameId = 200;
    reorder.push(packet, first, 1000, complete, loss);
    packet.packetCount = 1;
    packet.frameId = 201;
    reorder.push(packet, first, 1100, complete, loss);
    reorder.expire(1100 + kitvr::VideoReorder::kWaitUs - 1, complete, loss);
    if (!events.empty()) return 13;
    reorder.expire(1100 + kitvr::VideoReorder::kWaitUs, complete, loss);
    if (events != std::vector<int64_t>({-1, 201})) return 14;

    reorder.reset();
    events.clear();
    packet.packetCount = 2;
    packet.frameId = 300;
    reorder.push(packet, first, 1000, complete, loss);
    packet.frameId = 301;
    reorder.push(packet, first, 1100, complete, loss);
    reorder.push(packet, second, 1200, complete, loss);
    if (!events.empty()) return 15;
    packet.frameId = 300;
    packet.packetIdx = 1;
    reorder.push(packet, second, 1300, complete, loss);
    if (events != std::vector<int64_t>({300, -2})) return 16;

    reorder.reset();
    events.clear();
    packet.packetIdx = 0;
    packet.packetCount = 1;
    packet.frameId = UINT32_MAX;
    reorder.push(packet, first, 1000, complete, loss);
    packet.frameId = 0;
    reorder.push(packet, first, 1100, complete, loss);
    if (events != std::vector<int64_t>({UINT32_MAX, 0})) return 17;

    reorder.reset();
    events.clear();
    packet.packetCount = 2;
    packet.frameId = 400;
    reorder.push(packet, first, 1000, complete, loss);
    packet.packetCount = 1;
    packet.frameId = 401;
    reorder.push(packet, first, 1100, complete, loss);
    packet.frameId = 402;
    reorder.push(packet, first, 1200, complete, loss);
    if (events != std::vector<int64_t>({-1, 401, 402})) return 18;
    return 0;
}
