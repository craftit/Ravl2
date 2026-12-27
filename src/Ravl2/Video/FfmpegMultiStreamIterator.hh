// filepath: /home/charles/src/Ravl2/src/Ravl2/Video/FfmpegMultiStreamIterator.hh
//
// Created on September 12, 2025
//

#pragma once
#include <mutex>
#include <limits>
#include <functional>

#include <optional>

#include "Ravl2/Video/FfmpegResource.hh"
#include <memory>
#include <vector>
#include <map>
#include <deque>
#include <queue>
#include "Ravl2/Video/StreamIterator.hh"
#include "Ravl2/Video/FfmpegMediaContainer.hh"
#include "Ravl2/Pixel/PixelPlane.hh"

// Forward declarations for FFmpeg structures
struct AVFormatContext;
struct AVCodecContext;
struct AVPacket;
struct AVFrame;
struct AVStream;

// Always declared (even without WITH_GPMF) so the class layout does not depend on
// a macro that is private to Ravl2Video.
namespace Ravl2::GoPro
{
  class GpmfParser;
}

namespace Ravl2::Video
{
  //! Keeps frames at a lower rate than they arrive: each frame is kept or dropped by its time, so the kept frames
  //! average the target rate (30 fps to 20 keeps two frames in three).
  class FrameRateLimiter
  {
  public:
    //! @param period The time between kept frames, in microseconds; 0 or less keeps every frame.
    explicit FrameRateLimiter(int64_t period = 0) : mPeriod(period) {}

    //! True if the frame at time (microseconds) is to be kept.
    [[nodiscard]] bool keep(int64_t time)
    {
      if(mPeriod <= 0)
        return true;
      const int64_t arrival = mLastSeen ? time - *mLastSeen : 0;// The source's own frame interval
      mLastSeen = time;
      // A frame up to 60% of an arrival interval early counts as on time, so jitter doesn't drop a due frame.
      if(mDue && time < *mDue - (arrival * 6) / 10)
        return false;
      // Due from the previous due time, so the average rate is right; after a gap, from this frame.
      mDue = (mDue && time <= *mDue + mPeriod) ? *mDue + mPeriod : time + mPeriod;
      return true;
    }

  private:
    int64_t mPeriod = 0;
    std::optional<int64_t> mDue;
    std::optional<int64_t> mLastSeen;
  };

  //! Implementation of StreamIterator that provides frames for multiple streams in a FFmpeg-based media container
  //!
  //! This iterator maintains temporal ordering across all streams by buffering decoded frames
  //! in a priority queue sorted by presentation timestamp (PTS). The queue size is automatically
  //! calculated based on B-frame reordering requirements to minimize memory usage while ensuring
  //! correct temporal ordering (typically 32-128 frames depending on codec parameters).
  //!
  //! @note Thread Safety: This class is NOT thread-safe. Iterators share the underlying FFmpeg format
  //!       context and codec contexts with the container, so multiple iterators on the same
  //!       FfmpegMediaContainer must NOT be used concurrently from different threads.
  //!       For parallel processing, open a separate FfmpegMediaContainer per thread.
  //!
  //! @note Frame Cloning: For AVFoundation device captures on macOS, frames are automatically cloned
  //!       to prevent buffer pool exhaustion. This is detected automatically based on the input format.
  //!       Other capture formats (V4L2, DirectShow) do not currently require cloning.
  //!
  //! @note Keyframe Index: The keyframe index is built lazily on first seek.
  //!
  //! @note Timestamp Ordering: Frames are delivered in strict presentation timestamp order using frame PTS
  //!       (not packet PTS), which correctly handles B-frame reordering and multi-frame packets.
  class FfmpegMultiStreamIterator final : public StreamIterator
  {
  public:
    //! Constructor taking a container and a vector of stream indices to include
    //! If no stream indices are provided, all streams will be included
    FfmpegMultiStreamIterator(std::shared_ptr<FfmpegMediaContainer> container,
                              const std::vector<std::size_t>&streamIndices = {});

    //! Destructor - ensures proper clean-up of FFmpeg resources
    ~FfmpegMultiStreamIterator() override;

    //! Check if the iterator is at the end of all streams
    [[nodiscard]] bool isAtEnd() const override;

    //! Move to the next frame across all streams (returns the earliest frame in timeline order)
    VideoResult<void> next() override;

    //! Move to the previous frame across all streams
    VideoResult<void> previous() override;

    //! Seek to a specific timestamp across all streams
    VideoResult<void> seek(MediaTime timestamp, SeekFlags flags = SeekFlags::Precise) override;

    //! Seek to a specific frame/chunk index.
    //! @note Exact with a frame index (FileOptions::frameIndex): frame 'index' of the first video stream. Without
    //!   one, an estimate from the stream's start time and average frame rate: exact for constant-rate video without
    //!   gaps, otherwise possibly another frame (with no error). seek() by time is exact.
    VideoResult<void> seekToIndex(int64_t index) override;

    //! Get a specific frame by its unique ID
    //! @note This method creates a temporary iterator to seek to the frame, so it's not thread-safe
    //!       with respect to the original iterator. Do not call while using the iterator from another thread.
    //! @note Backward search is not implemented - only searches forward from the seek position.
    [[nodiscard]] VideoResult<std::shared_ptr<Frame>> getFrameById(StreamItemId id) const override;

    //! Reset the iterator to the beginning of all streams
    VideoResult<void> reset() override;

    //! Get the total duration of the streams (returns the longest stream duration)
    [[nodiscard]] MediaTime duration() const override;

    //! Check if the iterator can seek
    [[nodiscard]] bool canSeek() const override;

    //! Get the current position as a frame/chunk index: with a frame index (FileOptions::frameIndex), the current
    //! video frame's number; otherwise the number of next() calls since the start (not kept by seeks).
    [[nodiscard]] int64_t positionIndex() const override;

    //! Get the data element type held in the frames
    [[nodiscard]] std::type_info const& dataType() const override;

    //! Get the stream index for the current frame
    [[nodiscard]] std::size_t currentStreamIndex() const;

    //! A frame read but not yet decoded: calling it decodes the frame (null if that fails).
    using PendingFrameT = std::function<std::shared_ptr<Frame>()>;

    //! True when each frame can be decoded on its own, so reading can run ahead of decoding: a live capture
    //! device whose only stream is intra-only video (MJPEG, raw YUYV and the like).
    [[nodiscard]] bool canDeferDecode() const;

    //! @brief Read the next frame's packet without decoding it (requires canDeferDecode()).
    //! The packet's data is copied, so the device's buffer goes back to it at once. The returned function decodes
    //! it, on whatever thread calls it (calls are serialised); it keeps 'self' alive. Used by latest-frame capture
    //! to decode only the frames that are taken.
    //! Thread safety: reading (this) runs on one thread and the returned functions may run on another; don't use
    //! the iterator's other methods meanwhile.
    [[nodiscard]] static VideoResult<PendingFrameT> readPending(const std::shared_ptr<FfmpegMultiStreamIterator> &self);

  private:
    //! Decode a packet for a specific stream
    //! Returns a vector of frames (GPMF packets may produce multiple frames: GPS, gyro, accel)
    VideoResult<std::vector<std::shared_ptr<Frame>>> decodePacket(AVPacket* packet, std::size_t streamIndex);

    //! Convert an FFmpeg frame to our Frame type
    [[nodiscard]] std::shared_ptr<Frame> convertFrameToFrame(AVFrame* frame, std::size_t streamIndex, StreamItemId id);

    //! Generate a unique frame ID based on PTS and stream index
    [[nodiscard]] StreamItemId generateUniqueFrameId(AVFrame* frame, std::size_t localIndex);


    //! Create a video frame from FFmpeg data
    //! A planar YCbCr frame of the given family.
    template<template<typename, YCbCrFamily> class ImageT, typename CompT>
    [[nodiscard]] std::shared_ptr<Frame> createYCbCrFrame(YCbCrFamily family, AVFrame *frame, std::size_t localIndex, StreamItemId id);

    //! Packed 4:2:2 (YUYV, UYVY) straight to Array<PixelRGB8, 2>, with packed422ToRgb().
    [[nodiscard]] std::shared_ptr<Frame> createPacked422RgbFrame(AVFrame *frame, std::size_t localIndex, StreamItemId id);

    template<typename ImageT> [[nodiscard]] std::shared_ptr<FrameData<ImageT>> createVideoFrame(
      AVFrame* frame,
      std::size_t streamIndex,
      StreamItemId id);

    //! Create an audio chunk from FFmpeg data
    template<typename SampleT> [[nodiscard]] std::shared_ptr<FrameData<AudioChunk<SampleT>>> createAudioChunk(
      AVFrame *frame,
      std::size_t streamIndex,
      StreamItemId id);

    //! Create a metadata frame from FFmpeg data
    template<typename DataT> [[nodiscard]] std::shared_ptr<FrameData<DataT>> createMetadataFrame(
      AVFrame* frame,
      std::size_t streamIndex,
      StreamItemId id);

    //! Make an image from AVFrame data
    template<typename... PlaneTypes> bool makeImage(PlanarImage<2, PlaneTypes...>&img, const AVFrame* frame) const;

    //! Make a packed image from AVFrame data
    template<typename PixelT> bool makeImage(Array<PixelT,2>&img,const AVFrame* frame) const;

    //! Get direct access to the FfmpegMediaContainer
    [[nodiscard]] FfmpegMediaContainer& ffmpegContainer() const;

    //! Flush all codec contexts (skipping nullptr for DATA streams)
    void flushAllCodecs();

    //! Container for the media file
    std::shared_ptr<FfmpegMediaContainer> m_ffmpegContainer;

    //! Counts this iterator in the container's active-iterator count for as long as it exists. A member, so the
    //! count is released even if the constructor throws (the destructor wouldn't run then).
    struct ActiveIteratorGuard
    {
      explicit ActiveIteratorGuard(const std::shared_ptr<FfmpegMediaContainer> &container);
      ~ActiveIteratorGuard();
      ActiveIteratorGuard(const ActiveIteratorGuard &) = delete;
      ActiveIteratorGuard &operator=(const ActiveIteratorGuard &) = delete;
      FfmpegMediaContainer *mContainer = nullptr;
      int mPreviousCount = 0;//!< Iterators already active when this one was created
    };
    ActiveIteratorGuard m_activeIterator;

    //! Structure to store keyframe information for seeking
    struct KeyframeInfo
    {
      int64_t pts; //!< Presentation timestamp
      int64_t pos; //!< Byte position in file
      bool isKeyframe; //!< Whether this is a keyframe
      std::size_t streamIndex; //!< Stream index

      //! Compare operator for sorting
      bool operator<(const KeyframeInfo&other) const
      {
        return pts < other.pts;
      }
    };

    //! Vector to store keyframe information for each stream
    std::vector<std::vector<KeyframeInfo>> m_keyframeIndex;

    //! Flag to indicate if keyframe index has been built
    bool m_keyframeIndexBuilt = false;

    //! Build a keyframe index for faster seeking
    VideoResult<void> buildKeyframeIndex();

    //! Find the nearest keyframe to a given timestamp
    KeyframeInfo findNearestKeyframe(MediaTime timestamp, SeekFlags flags);

    //! List of stream indices we're tracking
    std::vector<std::size_t> m_streamIndices;

    //! FFmpeg codec contexts for each stream
    std::vector<AVCodecContext *> m_codecContexts;

    //! FFmpeg streams
    std::vector<AVStream *> m_streams;

    //! FFmpeg frames - container for decoded data
    std::vector<AVFramePtr> m_frames;// one per stream; null for DATA streams

    //! FFmpeg packet - container for compressed data
    AVPacketPtr m_packet;

    //! What a pixel format converter was made for; it's remade when any of these change.
    struct ScalerKey {
      int width = 0;
      int height = 0;
      int sourceFormat = -1;
      int targetFormat = -1;
      bool limitedRange = false;
      int colorspace = -1;
      bool targetLimitedRange = false;
      int chromaLocation = 0;
      bool operator==(const ScalerKey &) const = default;
    };
    struct Scaler {
      SwsContextPtr context;
      ScalerKey key;
    };
    //! Per-stream pixel format converters, created on first use.
    std::vector<Scaler> m_scalers;

    //! Convert a decoded frame to 'targetFormat' (an AVPixelFormat) with sws_scale, in limited or full range;
    //! null on failure.
    AVFramePtr convertVideoFrame(const AVFrame *frame, int targetFormat, bool targetLimitedRange, std::size_t localIndex);

    //! Streams whose frames arrived in a different YCbCr matrix from the one delivered (warned about once).
    std::vector<bool> m_warnedMatrix;

    //! Frame ID counters for each stream
    std::vector<StreamItemId> m_nextFrameIds;

    //! For each stream, the time (in the stream's time base) given to its next frame if that has no timestamp of its own: the
    //! previous frame's time plus its duration.
    std::vector<int64_t> m_nextFrameTime;

    //! For each stream, the time (in the stream's time base) of its next packet without a timestamp, in decoding
    //! order: the sum of the earlier ones' durations. Given to the packet as its opaque value, which a replaced
    //! decoder passes on to the frame (AV_CODEC_FLAG_COPY_OPAQUE).
    std::vector<int64_t> m_packetTime;
    //! For each stream: its decoder was replaced without going back (the file can't seek), so the frames held by the
    //! old one and those up to the next keyframe are lost. The next frame without a timestamp takes its packet's time
    //! (m_packetTime) rather than following on from the last one, so the frames after the gap keep their times.
    std::vector<bool> m_resyncTime;
    //! The time frameTime() last gave, in its stream's time base.
    int64_t m_frameTimeGiven = 0;

    //! Counts frames into the presentation queue, to keep equal times in decoding order.
    uint64_t m_queueSequence = 0;

    //! A decoded frame's time: its timestamp, or for a frame without one, the previous frame's time plus its duration.
    [[nodiscard]] MediaTime frameTime(const AVFrame *frame, std::size_t localIndex);

    //! Number of bits needed to represent the stream index in frame IDs
    std::size_t m_streamBits = 0;

    //! Current stream index (which stream the current frame belongs to)
    std::size_t m_currentStreamIndex = 0;

    //! Frame counter for positionIndex()
    int64_t m_frameCounter = 0;

    //! Indicates if we've reached the end of all streams
    bool m_isAtEnd = false;

    //! Flag to track if we recently performed a seek operation
    bool m_wasSeekOperation = false;
    //! Timestamp of the last frame made current, so previous() can step back from the end of the stream.
    std::optional<MediaTime> m_lastFrameTime;

    //! A decoded frame kept for previous(), and its local stream index.
    struct KeptFrame
    {
      std::shared_ptr<Frame> frame;
      std::size_t streamIndex = 0;
    };
    //! The frames just before the current one, in order, the last immediately before it, so previous() takes one
    //! instead of decoding forward from a keyframe again (FileOptions::stepBackFrames at most). Valid only while
    //! the current frame's time is m_keptBefore: a seek or a move elsewhere empties it; next() from that frame
    //! adds the frame it leaves, so stepping back and forth stays cheap.
    std::deque<KeptFrame> m_kept;
    std::optional<MediaTime> m_keptBefore;
    //! The time of the first frame read after the last seek to a keyframe: stepping back from it, previous()
    //! starts its search further back.
    std::optional<MediaTime> m_keyframeTime;

    //! Forget the kept frames.
    void clearKept()
    {
      m_kept.clear();
      m_keptBefore.reset();
    }

    //! Live devices running faster than asked: drops video frames to the rate asked for.
    FrameRateLimiter m_rateLimiter;

    //! Fill the packet queue with decoded frames in presentation order
    //! Reads and decodes packets from all streams until the queue reaches m_minQueueSize.
    //! Frames are sorted by their presentation timestamp (frame PTS) to handle B-frame reordering.
    //! Read packets until frontIsReady(), or with 'topUp' just one (reading ahead).
    VideoResult<void> fillPacketQueue(bool topUp = false);


    //! Seek the demuxer to 'target' (us) as 'flags' say (to a keyframe at or after it for Next, else at or before
    //! it), flush the decoders, and read the first frame there.
    VideoResult<void> seekAndRead(int64_t target, SeekFlags flags);

    //! The frame times of the first stream the container has a frame index for, and its local index; null if none.
    [[nodiscard]] const std::vector<MediaTime> *indexedFrameTimes(std::size_t &localIndex) const;

    //! A video frame decoded but not yet converted (a reference to the decoder's buffers): converted when it
    //! becomes the current frame. A seek passing over frames before its target leaves them so.
    class PendingVideoFrame final : public Frame
    {
    public:
      PendingVideoFrame(StreamItemId id, MediaTime timestamp, std::size_t localIndex, int64_t following, std::shared_ptr<AVFrame> frame)
          : Frame(id, timestamp, StreamType::Video), mLocalIndex(localIndex), mFollowing(following), mFrame(std::move(frame))
      {}
      [[nodiscard]] bool isValid() const override { return false; }
      [[nodiscard]] std::any frameData() const override { return {}; }
      [[nodiscard]] const std::type_info &dataType() const override { return typeid(void); }
      [[nodiscard]] std::size_t localIndex() const { return mLocalIndex; }
      [[nodiscard]] const std::shared_ptr<AVFrame> &frame() const { return mFrame; }
      //! The time (stream time base) a frame without its own would have followed on from.
      [[nodiscard]] int64_t following() const { return mFollowing; }

    private:
      std::size_t mLocalIndex;
      int64_t mFollowing;
      std::shared_ptr<AVFrame> mFrame;
    };

    //! The Frame for a decoded frame: a PendingVideoFrame for video from a file, else converted now.
    std::shared_ptr<Frame> decodedFrameFor(AVFrame *frame, std::size_t localIndex, StreamItemId id);

    //! Convert a pending frame, with the time it was decoded with. Null if that fails.
    std::shared_ptr<Frame> convertPending(const PendingVideoFrame &pending);

    //! Frames earlier than this are left unconverted by next() (PendingVideoFrame): set by PassOver.
    std::optional<MediaTime> m_passOverBefore;

    //! Passes over frames before 'before' while it lives; at the end of the outermost, a current frame left
    //! unconverted is converted.
    class PassOver
    {
    public:
      PassOver(FfmpegMultiStreamIterator &iterator, MediaTime before);
      ~PassOver();
      PassOver(const PassOver &) = delete;
      PassOver &operator=(const PassOver &) = delete;

    private:
      FfmpegMultiStreamIterator &mIterator;
      std::optional<MediaTime> mPrevious;
    };

    //! What readPacket() returns when a capture device has stopped delivering.
    static constexpr int StalledDevice = std::numeric_limits<int>::min();

    //! av_read_frame(), waiting for a live device's next frame up to its read timeout.
    //! @return av_read_frame's result, or StalledDevice.
    int readPacket(AVPacket *packet);

    //! Serialises decoding by functions from readPending().
    std::mutex m_decodeMutex;

    //! Packet buffer for presentation timestamp ordering
    struct PacketInfo
    {
      std::shared_ptr<Frame> frame;  //!< Decoded frame
      std::size_t streamIndex;       //!< Local stream index (index into m_streamIndices)
      int64_t pts;                   //!< Presentation timestamp in microseconds
      uint64_t sequence = 0;         //!< Order the frame was decoded in
    };

    //! Comparator for min-heap (smallest PTS has highest priority)
    struct PacketInfoComparator
    {
      bool operator()(const PacketInfo& a, const PacketInfo& b) const
      {
        // Return true if a should come AFTER b (lower priority)
        // For min-heap: larger PTS = lower priority. Equal times keep their decoding order: a heap on its own
        // doesn't, and files without timestamps (raw H.264, where every frame used to read as 0) came out scrambled.
        if(a.pts != b.pts)
          return a.pts > b.pts;
        return a.sequence > b.sequence;
      }
    };

    //! Priority queue for presentation ordering (min-heap by PTS)
    std::priority_queue<PacketInfo, std::vector<PacketInfo>, PacketInfoComparator> m_packetQueue;

    //! The earliest queued frame is known to come next: every other stream delivering frames has reached its time,
    //! the queue is at its depth, or the input has ended.
    [[nodiscard]] bool frontIsReady() const;

    //! Stream 'localIndex' delivers frames (it has a decoder, or is GoPro metadata).
    [[nodiscard]] bool deliversFrames(std::size_t localIndex) const;

    //! Queue a frame, noting how far its stream has reached.
    //! @return False if the frame showed a decoder's recovery went back too little, and decoding has gone further
    //! back: drop the rest of the packet's frames.
    bool queueFrame(const PacketInfo &info);

    //! Empty the queue (after a seek or reset).
    void clearPacketQueue();

    //! The latest time (us) queued from each stream since the queue was last cleared.
    std::vector<int64_t> m_streamReached;

    //! The latest time (us) delivered from each stream since the queue was last cleared.
    std::vector<int64_t> m_streamDelivered;

    //! The earliest packet time (us) sent to each stream's decoder since the decoders were last flushed.
    std::vector<int64_t> m_sentFrom;

    //! After a decoder was replaced and decoding went back to an earlier keyframe: each stream's frames up to this
    //! time (us) were queued already, and aren't queued again. Cleared with the queue.
    std::vector<int64_t> m_dropUpTo;

    //! A replaced decoder's stream is decoded again from a keyframe at or before its last delivered frame: until
    //! its first frame shows where decoding started, going further back if that was later.
    struct Recovery
    {
      std::size_t localIndex = 0;
      int64_t from = 0;      //!< Decoding must start at or before this time (us): the last frame delivered, or queued
      int64_t seekPoint = 0; //!< Where the last seek asked for, in the stream's time base
      int64_t back = 0;      //!< How much further back the next try goes, in the stream's time base
    };
    std::optional<Recovery> m_recovery;

    //! Seek stream 'localIndex' to the keyframe at or before 'target' (its time base) and flush the decoders.
    bool seekForRecovery(std::size_t localIndex, int64_t target);

    //! The last decode failed because FfmpegMediaContainer::simulateDecoderFailure() asked it to.
    bool m_simulatedFailure = false;

    //! @brief Stream 'localIndex''s decoder failed on 'packet': if it was a hardware decoder, go on with a software
    //! one. A file that can seek is decoded again from a keyframe at or before the stream's last frame delivered
    //! (further back if the first frame decoded again shows it must be), so no frame is lost or repeated; a live
    //! stream, or one that can't seek, goes on from its next keyframe. A failure while draining the decoders at
    //! the end of the file isn't recovered.
    //! @return True if a decoder was replaced (the packet has been dealt with); false to skip the packet.
    bool recoverDecoder(std::size_t localIndex, const AVPacket &packet);

    //! The minimum buffer size for presentation ordering
    //! Must be large enough to contain all frames needed for temporal reordering (including B-frames)
    //! This is calculated based on B-frame reordering distance (max_b_frames), not GOP size,
    //! to minimize memory usage while ensuring correct temporal ordering.
    std::size_t m_minQueueSize = 64; // Default, updated in constructor

    //! Calculate appropriate queue size based on stream properties
    void calculateQueueSize();

    //! Maximum number of keyframes we will index on open.
    static constexpr std::size_t MAX_KEYFRAME_INDEX= 10000;

    //! Last delivered PTS for timestamp validation (only checked in debug builds).
    //! Always present so the class layout doesn't depend on NDEBUG.
    [[maybe_unused]] int64_t m_lastDeliveredPts = -1;

    //! Max frame search when looking for a time code.
    static constexpr int MAX_FRAME_SEARCH = 30;

    //! Flag indicating if frames need to be cloned to prevent buffer pool exhaustion
    //! Currently only required for AVFoundation on macOS, which has very limited buffer pools.
    //! Frames are cloned immediately because:
    //! 1. Frames may be held by user code in another thread during processing
    //! 2. Multiple frames may be queued internally before delivery
    //! 3. AVFoundation's buffer pool is very small (typically 3-4 buffers)
    //! Other capture formats (V4L2, DirectShow) don't exhibit this issue in practice.
    bool m_needsFrameClone = false;

    //! Verbose logging.
    bool mVerbose = false;

    //! Deleter defined in the .cc so GpmfParser can stay incomplete here.
    struct GpmfParserDeleter
    {
      void operator()(GoPro::GpmfParser *parser) const;
    };

    //! GPMF parser instance for this iterator (null unless built WITH_GPMF).
    //! Each iterator needs its own parser to maintain an independent state (mNextId)
    //! Always declared: WITH_GPMF is a PRIVATE define of Ravl2Video, so making this
    //! member conditional gives clients a smaller object than the library expects.
    std::unique_ptr<GoPro::GpmfParser, GpmfParserDeleter> m_gpmfParser;
  };
} // namespace Ravl2::Video
