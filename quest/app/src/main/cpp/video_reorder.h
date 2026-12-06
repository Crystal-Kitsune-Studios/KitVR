#pragma once

#include <optional>
#include <utility>

#include "video_frame.h"

namespace kitvr {

// Hold at most one newer frame briefly while packets for the previous one arrive.
class VideoReorder {
public:
    static constexpr uint64_t kWaitUs = 10000;

    void reset() {
        current_.reset();
        next_.reset();
        deadline_ = 0;
    }

    int pollTimeoutMs() const { return next_ ? 10 : 100; }

    template <typename Complete, typename Loss>
    void expire(uint64_t now, Complete&& complete, Loss&& loss) {
        if (next_ && now >= deadline_) promote(complete, loss);
    }

    template <typename Complete, typename Loss>
    void push(const VideoHeader& header, const uint8_t* payload, uint64_t now,
              Complete&& complete, Loss&& loss) {
        expire(now, complete, loss);
        if (!current_) current_.emplace(header);

        if (header.frameId != current_->id) {
            if (static_cast<int32_t>(header.frameId - current_->id) <= 0) return;
            if (current_->delivered || current_->isRejected()) {
                if (header.frameId != current_->id + 1u) loss(false);
                current_.emplace(header);
            } else {
                if (next_ && header.frameId != next_->id) {
                    if (static_cast<int32_t>(header.frameId - next_->id) <= 0) return;
                    promote(complete, loss);
                    push(header, payload, now, complete, loss);
                    return;
                }
                if (!next_) {
                    next_.emplace(header);
                    deadline_ = now + kWaitUs;
                }
                add(*next_, header, payload, complete, loss, false);
                return;
            }
        }
        add(*current_, header, payload, complete, loss, true);
        if (next_ && (current_->delivered || current_->isRejected())) promote(complete, loss);
    }

private:
    template <typename Complete, typename Loss>
    static void add(VideoFrame& frame, const VideoHeader& header, const uint8_t* payload,
                    Complete& complete, Loss& loss, bool current) {
        if (frame.delivered) return;
        const bool rejected = frame.isRejected();
        const auto result = frame.add(header, payload);
        if (current && result == VideoFrame::Result::Invalid && !rejected) loss(true);
        if (current && result == VideoFrame::Result::Complete) {
            frame.delivered = true;
            complete(frame);
        }
    }

    template <typename Complete, typename Loss>
    void promote(Complete& complete, Loss& loss) {
        if (!current_->delivered && !current_->isRejected()) loss(false);
        if (next_->id != current_->id + 1u) loss(false);
        current_ = std::move(next_);
        next_.reset();
        deadline_ = 0;
        if (current_->isRejected()) loss(true);
        if (current_->isComplete()) {
            current_->delivered = true;
            complete(*current_);
        }
    }

    std::optional<VideoFrame> current_;
    std::optional<VideoFrame> next_;
    uint64_t deadline_ = 0;
};

}  // namespace kitvr
