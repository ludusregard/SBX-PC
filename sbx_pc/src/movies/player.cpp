#include "movies/player.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/log.h>
#include <libavutil/mem.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
}

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

namespace movies {

namespace {

constexpr int kSampleRate = 48000;  // our audio output's
constexpr size_t kFramesAhead = 6;
constexpr size_t kSamplesAhead = kSampleRate * 2;  // stereo samples kept decoded
constexpr size_t kIoBufferSize = 64 * 1024;

using Clock = std::chrono::steady_clock;

// 64-bit file positions.
int Seek64(FILE* file, int64_t offset, int whence) {
#ifdef _WIN32
  return _fseeki64(file, offset, whence);
#else
  return fseeko(file, offset, whence);
#endif
}

int64_t Tell64(FILE* file) {
#ifdef _WIN32
  return _ftelli64(file);
#else
  return ftello(file);
#endif
}

FILE* OpenForReading(const std::filesystem::path& path) {
#ifdef _WIN32
  return _wfopen(path.c_str(), L"rb");
#else
  return std::fopen(path.c_str(), "rb");
#endif
}

int ReadFile(void* opaque, uint8_t* buffer, int size) {
  size_t read = std::fread(buffer, 1, size_t(size), static_cast<FILE*>(opaque));
  return read ? int(read) : AVERROR_EOF;
}

int64_t SeekFile(void* opaque, int64_t offset, int whence) {
  FILE* file = static_cast<FILE*>(opaque);
  if (whence == AVSEEK_SIZE) {
    int64_t at = Tell64(file);
    Seek64(file, 0, SEEK_END);
    int64_t size = Tell64(file);
    Seek64(file, at, SEEK_SET);
    return size;
  }
  return Seek64(file, offset, whence & ~AVSEEK_FORCE) == 0 ? Tell64(file) : -1;
}

// The best stream of a type and a decoder for it.
struct Decoder {
  int stream = -1;
  AVCodecContext* context = nullptr;
  ~Decoder() { avcodec_free_context(&context); }
  bool Open(AVFormatContext* format, AVMediaType type) {
    stream = av_find_best_stream(format, type, -1, -1, nullptr, 0);
    const AVCodec* codec =
        stream >= 0 ? avcodec_find_decoder(format->streams[stream]->codecpar->codec_id) : nullptr;
    context = codec ? avcodec_alloc_context3(codec) : nullptr;
    if (context) {
      // FFmpeg is built without assembly, so HEVC and H.264 need threads; 0 = one a core.
      context->thread_count = 0;
    }
    if (!context ||
        avcodec_parameters_to_context(context, format->streams[stream]->codecpar) < 0 ||
        avcodec_open2(context, codec, nullptr) < 0) {
      avcodec_free_context(&context);
      stream = -1;
      return false;
    }
    return true;
  }
  const char* CodecName() const { return context ? context->codec->name : "none"; }
};

std::mutex g_sounding_mutex;
Player* g_sounding = nullptr;

}  // namespace

struct Player::Impl {
  std::filesystem::path path;
  FILE* file = nullptr;
  AVIOContext* io = nullptr;
  AVFormatContext* format = nullptr;
  Decoder video, audio;
  SwrContext* resampler = nullptr;  // the sound to 48 kHz stereo floats
  bool warned_format = false;
  double video_time_base = 0;
  int64_t first_video_pts = AV_NOPTS_VALUE;
  int64_t frame_duration_us = 33367;  // 29.97 fps, replaced by the stream's

  std::thread thread;
  std::mutex mutex;
  std::condition_variable wake;
  bool stop = false;
  bool decoded_all = false;
  std::deque<Frame> frames;    // decoded, not yet shown
  std::vector<Frame> unused;   // planes to reuse
  Frame shown;
  bool have_shown = false;
  std::deque<float> samples;   // interleaved stereo

  bool started = false, paused = false;
  Clock::time_point start_time;
  Clock::duration paused_for{};
  Clock::time_point paused_at;

  ~Impl() {
    {
      std::lock_guard<std::mutex> lock(mutex);
      stop = true;
    }
    wake.notify_all();
    if (thread.joinable()) {
      thread.join();
    }
    swr_free(&resampler);
    avformat_close_input(&format);
    if (io) {
      av_freep(&io->buffer);
      avio_context_free(&io);
    }
    if (file) {
      std::fclose(file);
    }
  }

  // Under the mutex.
  int64_t NowUs() const {
    if (!started) {
      return 0;
    }
    Clock::time_point now = paused ? paused_at : Clock::now();
    return std::chrono::duration_cast<std::chrono::microseconds>(now - start_time - paused_for)
        .count();
  }

  bool Init(std::string& error) {
    file = OpenForReading(path);
    if (!file) {
      error = "can't be opened";
      return false;
    }
    uint8_t* buffer = static_cast<uint8_t*>(av_malloc(kIoBufferSize));
    io = buffer ? avio_alloc_context(buffer, int(kIoBufferSize), 0, file, ReadFile, nullptr,
                                     SeekFile)
                : nullptr;
    format = avformat_alloc_context();
    if (!io || !format) {
      av_free(buffer);
      error = "out of memory";
      return false;
    }
    format->pb = io;
    if (avformat_open_input(&format, nullptr, nullptr, nullptr) < 0 ||
        avformat_find_stream_info(format, nullptr) < 0) {
      error = "isn't a movie FFmpeg reads";
      return false;
    }
    if (!video.Open(format, AVMEDIA_TYPE_VIDEO)) {
      error = "has no video our FFmpeg decodes (WMV3, HEVC or H.264)";
      return false;
    }
    if (audio.Open(format, AVMEDIA_TYPE_AUDIO) && !OpenResampler()) {
      avcodec_free_context(&audio.context);
      audio.stream = -1;
    }
    AVStream* stream = format->streams[video.stream];
    video_time_base = av_q2d(stream->time_base);
    if (stream->avg_frame_rate.num > 0) {
      frame_duration_us = int64_t(1e6 / av_q2d(stream->avg_frame_rate));
    }
    thread = std::thread([this] { Decode(); });
    return true;
  }

  // Any rate, layout and format to 48 kHz interleaved stereo floats, surround downmixed.
  bool OpenResampler() {
    AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    AVChannelLayout in{};
    if (audio.context->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC) {
      av_channel_layout_default(&in, audio.context->ch_layout.nb_channels);
    } else if (av_channel_layout_copy(&in, &audio.context->ch_layout) < 0) {
      return false;
    }
    int result = swr_alloc_set_opts2(&resampler, &stereo, AV_SAMPLE_FMT_FLT, kSampleRate, &in,
                                     audio.context->sample_fmt, audio.context->sample_rate, 0,
                                     nullptr);
    av_channel_layout_uninit(&in);
    return result >= 0 && swr_init(resampler) >= 0;
  }

  std::string Describe() const {
    std::string text = std::string(video.CodecName());
    if (audio.stream >= 0) {
      text += " and " + std::string(audio.CodecName());
    }
    return text;
  }

  void TakeVideo(AVFrame* decoded) {
    // 4:2:0 only; 9-16 bit little-endian samples are cut to their top 8 bits.
    const AVPixFmtDescriptor* desc =
        av_pix_fmt_desc_get(static_cast<AVPixelFormat>(decoded->format));
    const bool planar_420 = desc && desc->nb_components == 3 &&
                            (desc->flags & AV_PIX_FMT_FLAG_PLANAR) &&
                            !(desc->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_BE)) &&
                            desc->log2_chroma_w == 1 && desc->log2_chroma_h == 1;
    const int depth = planar_420 ? desc->comp[0].depth : 0;
    if (depth < 8 || depth > 16) {
      if (!warned_format) {
        warned_format = true;
        std::fprintf(stderr, "movies: %s: frames aren't YUV 4:2:0 (%s), not shown\n",
                     path.string().c_str(), desc ? desc->name : "unknown");
      }
      return;
    }
    int64_t pts = decoded->best_effort_timestamp;
    if (pts == AV_NOPTS_VALUE) {
      pts = decoded->pts;
    }
    std::unique_lock<std::mutex> lock(mutex);
    if (first_video_pts == AV_NOPTS_VALUE) {
      first_video_pts = pts;
    }
    Frame frame;
    if (!unused.empty()) {
      frame = std::move(unused.back());
      unused.pop_back();
    }
    lock.unlock();
    frame.time_us = int64_t((pts - first_video_pts) * video_time_base * 1e6);
    // Each frame's own length when the file has one, so a VFR movie's last
    // frame ends on time; else the stream's average.
    frame.duration_us = decoded->duration > 0
                            ? int64_t(decoded->duration * video_time_base * 1e6)
                            : frame_duration_us;
    frame.width = uint32_t(decoded->width);
    frame.height = uint32_t(decoded->height);
    auto copy = [depth](std::vector<uint8_t>& out, const uint8_t* in, int pitch,
                        uint32_t width, uint32_t height) {
      out.resize(size_t(width) * height);
      for (uint32_t row = 0; row < height; row++) {
        uint8_t* to = out.data() + size_t(row) * width;
        const uint8_t* from = in + ptrdiff_t(row) * pitch;
        if (depth == 8) {
          std::memcpy(to, from, width);
          continue;
        }
        for (uint32_t x = 0; x < width; x++) {
          uint16_t value = uint16_t(from[2 * x] | (from[2 * x + 1] << 8));
          to[x] = uint8_t(value >> (depth - 8));
        }
      }
    };
    copy(frame.y, decoded->data[0], decoded->linesize[0], frame.width, frame.height);
    copy(frame.u, decoded->data[1], decoded->linesize[1], frame.width / 2, frame.height / 2);
    copy(frame.v, decoded->data[2], decoded->linesize[2], frame.width / 2, frame.height / 2);
    lock.lock();
    frames.push_back(std::move(frame));
  }

  void TakeAudio(AVFrame* decoded) {
    // The resampler may hold some back; a null input flushes it.
    int room = swr_get_out_samples(resampler, decoded ? decoded->nb_samples : 0);
    if (room <= 0) {
      return;
    }
    std::vector<float> converted(size_t(room) * 2);
    uint8_t* out = reinterpret_cast<uint8_t*>(converted.data());
    int count = swr_convert(resampler, &out, room,
                            decoded ? const_cast<const uint8_t**>(decoded->extended_data) : nullptr,
                            decoded ? decoded->nb_samples : 0);
    if (count <= 0) {
      return;
    }
    std::lock_guard<std::mutex> lock(mutex);
    samples.insert(samples.end(), converted.begin(), converted.begin() + 2 * count);
  }

  // Sends a packet, null to flush, and takes what the decoder gives back.
  void Run(Decoder& decoder, const AVPacket* packet, AVFrame* decoded) {
    if (avcodec_send_packet(decoder.context, packet) < 0 && packet) {
      return;
    }
    while (avcodec_receive_frame(decoder.context, decoded) == 0) {
      if (&decoder == &video) {
        TakeVideo(decoded);
      } else {
        TakeAudio(decoded);
      }
      av_frame_unref(decoded);
    }
  }

  // Decodes until the frames and the sound are both far enough ahead.
  void Decode() {
    AVPacket* packet = av_packet_alloc();
    AVFrame* decoded = av_frame_alloc();
    while (true) {
      {
        std::unique_lock<std::mutex> lock(mutex);
        wake.wait(lock, [this] {
          return stop || frames.size() < kFramesAhead ||
                 (audio.stream >= 0 && samples.size() < 2 * kSamplesAhead);
        });
        if (stop) {
          break;
        }
      }
      if (av_read_frame(format, packet) < 0) {
        Run(video, nullptr, decoded);
        if (audio.stream >= 0) {
          Run(audio, nullptr, decoded);
          TakeAudio(nullptr);  // what the resampler held back
        }
        std::lock_guard<std::mutex> lock(mutex);
        decoded_all = true;
        break;
      }
      if (packet->stream_index == video.stream) {
        Run(video, packet, decoded);
      } else if (packet->stream_index == audio.stream) {
        Run(audio, packet, decoded);
      }
      av_packet_unref(packet);
    }
    av_frame_free(&decoded);
    av_packet_free(&packet);
  }
};

Player::Player(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Player::~Player() {
  std::lock_guard<std::mutex> lock(g_sounding_mutex);
  if (g_sounding == this) {
    g_sounding = nullptr;
  }
}

std::unique_ptr<Player> Player::Open(const std::filesystem::path& path, std::string* error) {
  static std::once_flag log_level;
  std::call_once(log_level, [] { av_log_set_level(AV_LOG_ERROR); });
  auto impl = std::make_unique<Impl>();
  impl->path = path;
  std::string why;
  if (!impl->Init(why)) {
    if (error) {
      *error = why;
    }
    return nullptr;
  }
  return std::unique_ptr<Player>(new Player(std::move(impl)));
}

bool Player::HasSound() const { return impl_->audio.stream >= 0; }

std::string Player::Codecs() const { return impl_->Describe(); }

void Player::Start() {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  impl_->started = true;
  impl_->paused = false;
  impl_->start_time = Clock::now();
  impl_->paused_for = {};
}

void Player::Pause() {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  if (impl_->started && !impl_->paused) {
    impl_->paused = true;
    impl_->paused_at = Clock::now();
  }
}

void Player::Resume() {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  if (impl_->started && impl_->paused) {
    impl_->paused = false;
    impl_->paused_for += Clock::now() - impl_->paused_at;
  }
}

const Frame* Player::CurrentFrame() {
  Impl& m = *impl_;
  std::lock_guard<std::mutex> lock(m.mutex);
  int64_t now = m.NowUs();
  bool taken = false;
  while (!m.frames.empty() && (!m.have_shown || m.frames.front().time_us <= now)) {
    if (m.have_shown) {
      m.unused.push_back(std::move(m.shown));
    }
    m.shown = std::move(m.frames.front());
    m.frames.pop_front();
    m.have_shown = true;
    taken = true;
  }
  if (taken) {
    m.wake.notify_all();
  }
  return m.have_shown ? &m.shown : nullptr;
}

bool Player::Ended() {
  Impl& m = *impl_;
  std::lock_guard<std::mutex> lock(m.mutex);
  if (!m.decoded_all || !m.frames.empty()) {
    return false;
  }
  return !m.have_shown || m.NowUs() >= m.shown.time_us + m.shown.duration_us;
}

void Player::MixAudio(float* out, size_t count) {
  Impl& m = *impl_;
  std::lock_guard<std::mutex> lock(m.mutex);
  if (!m.started || m.paused) {
    return;
  }
  size_t available = std::min(m.samples.size() / 2, count);
  for (size_t i = 0; i < 2 * available; i++) {
    out[i] += m.samples[i];
  }
  m.samples.erase(m.samples.begin(), m.samples.begin() + ptrdiff_t(2 * available));
  if (available) {
    m.wake.notify_all();
  }
}

void SetSounding(Player* player) {
  std::lock_guard<std::mutex> lock(g_sounding_mutex);
  g_sounding = player;
}

void MixSoundingAudio(float* out, size_t samples) {
  std::lock_guard<std::mutex> lock(g_sounding_mutex);
  if (g_sounding) {
    g_sounding->MixAudio(out, samples);
  }
}

}  // namespace movies
