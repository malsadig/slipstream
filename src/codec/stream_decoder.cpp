#include "slipstream/stream_decoder.hpp"

void StreamDecoder::feed(std::span<const std::byte> input, StreamDecodeResult& result) {
    result.messages.clear();
    result.error = error_;

    if (error_ != CodecError::NONE) {
        return;
    }

    for (auto byte : input) {
        pending_.push_back(byte);
    }

    auto consumed {0uz};

    while (consumed < pending_.size()) {
        const auto decoded = decodeOne(
            std::span<const std::byte>{pending_}.subspan(consumed)
        );

        if (decoded.status == DecodeStatus::COMPLETE) {
            result.messages.push_back(*decoded.message);
            consumed += decoded.bytes_consumed;
        } else if (decoded.status == DecodeStatus::NEED_MORE) {
            break;
        } else {
            error_ = decoded.error;
            result.error = decoded.error;
            break;
        }
    }

    pending_.erase(
        pending_.begin(),
        pending_.begin() + consumed
    );
}

StreamDecodeResult StreamDecoder::feed(std::span<const std::byte> input) {
    StreamDecodeResult result{};
    feed(input, result);
    return result;
}

CodecError StreamDecoder::finish() {
    if (error_ == CodecError::NONE && !pending_.empty()) {
        error_ = CodecError::TRUNCATED_INPUT;
    }
    return error_;
}