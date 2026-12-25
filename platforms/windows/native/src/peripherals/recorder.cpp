#include "recorder.hpp"

#include <audioclient.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <deque>

#include "capture_effects.hpp"

namespace rimes::windows::peripherals {
using Microsoft::WRL::ComPtr;
namespace {
constexpr std::int64_t kSecond = 10'000'000;
constexpr int kRate = 48000, kChannels = 2;
struct Failure : std::runtime_error { using std::runtime_error::runtime_error; };
void Require(HRESULT result, const char* message) {
  if (FAILED(result)) throw Failure(message);
}
// Media Foundation is missing on the "N" editions. Linking it would keep the
// whole program from starting there.
struct MediaFoundation {
  HMODULE platform = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  HMODULE files = LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  decltype(&MFStartup) startup = nullptr;
  decltype(&MFShutdown) shutdown = nullptr;
  decltype(&MFCreateMediaType) media_type = nullptr;
  decltype(&MFCreateMemoryBuffer) memory = nullptr;
  decltype(&MFCreateSample) sample = nullptr;
  decltype(&MFCreateAttributes) attributes = nullptr;
  decltype(&MFCreateSinkWriterFromURL) writer = nullptr;
  bool started = false;
  template <class Function>
  bool Load(HMODULE module, const char* name, Function& function) {
    function = module ? reinterpret_cast<Function>(reinterpret_cast<void*>(GetProcAddress(module, name))) : nullptr;
    return function != nullptr;
  }
  MediaFoundation() {
    if (!Load(platform, "MFStartup", startup) || !Load(platform, "MFShutdown", shutdown) ||
        !Load(platform, "MFCreateMediaType", media_type) || !Load(platform, "MFCreateMemoryBuffer", memory) ||
        !Load(platform, "MFCreateSample", sample) || !Load(platform, "MFCreateAttributes", attributes) ||
        !Load(files, "MFCreateSinkWriterFromURL", writer) || FAILED(startup(MF_VERSION, MFSTARTUP_LITE)))
      throw Failure("这台电脑的 Windows 没有视频组件。请在系统设置的“可选功能”里安装“媒体功能包”后再录屏。");
    started = true;
  }
  ~MediaFoundation() {
    if (started) shutdown();
    if (files) FreeLibrary(files);
    if (platform) FreeLibrary(platform);
  }
};
// One device, always read as 48 kHz stereo; Windows converts.
class AudioInput {
 public:
  AudioInput(bool loopback) {
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDevice> device;
    const auto* missing = loopback ? "没有可以录制的声音输出设备。" : "没有找到麦克风，或系统设置不允许桌面应用使用它。";
    Require(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices)), missing);
    Require(devices->GetDefaultAudioEndpoint(loopback ? eRender : eCapture, eConsole, &device), missing);
    Require(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(client_.GetAddressOf())), missing);
    WAVEFORMATEX format{WAVE_FORMAT_PCM, kChannels, kRate, kRate * kChannels * 2, kChannels * 2, 16, 0};
    const DWORD flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY |
        (loopback ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0);
    Require(client_->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, kSecond, 0, &format, nullptr), missing);
    Require(client_->GetService(IID_PPV_ARGS(&capture_)), missing);
    Require(client_->Start(), missing);
  }
  ~AudioInput() { client_->Stop(); }
  void Read(bool keep) {
    for (;;) {
      BYTE* data = nullptr;
      UINT32 frames = 0;
      DWORD flags = 0;
      const auto result = capture_->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
      if (result == AUDCLNT_S_BUFFER_EMPTY) return;
      Require(result, "声音设备已断开");
      if (keep) {
        const auto* samples = reinterpret_cast<const std::int16_t*>(data);
        const auto count = static_cast<std::size_t>(frames) * kChannels;
        if (flags & AUDCLNT_BUFFERFLAGS_SILENT) queue_.insert(queue_.end(), count, std::int16_t{0});
        else queue_.insert(queue_.end(), samples, samples + count);
      }
      capture_->ReleaseBuffer(frames);
    }
  }
  // Loopback delivers nothing while nothing plays, so gaps become silence.
  void Mix(std::vector<int>& into) {
    const auto count = (std::min)(into.size(), queue_.size());
    for (std::size_t i = 0; i < count; ++i) into[i] += queue_[i];
    queue_.erase(queue_.begin(), queue_.begin() + static_cast<std::ptrdiff_t>(count));
    // Two clocks drift apart; never let sound lag behind by more than this.
    constexpr std::size_t limit = kRate * kChannels / 2;
    if (queue_.size() > limit) queue_.erase(queue_.begin(), queue_.end() - static_cast<std::ptrdiff_t>(limit / 2));
  }
  void Clear() { queue_.clear(); }

 private:
  ComPtr<IAudioClient> client_;
  ComPtr<IAudioCaptureClient> capture_;
  std::deque<std::int16_t> queue_;
};
class Writer {
 public:
  Writer(const MediaFoundation& api, const std::filesystem::path& file, SIZE size, int fps, bool sound) : api_(api), size_(size) {
    ComPtr<IMFAttributes> attributes;
    Require(api.attributes(&attributes, 1), "无法开始写入视频。");
    attributes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    Require(api.writer(file.c_str(), nullptr, attributes.Get(), &writer_), "无法开始写入视频。");
    ComPtr<IMFMediaType> out, in;
    Require(api.media_type(&out), "无法开始写入视频。");
    out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    out->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    out->SetUINT32(MF_MT_AVG_BITRATE, static_cast<UINT32>((std::max)(1'000'000.0, size.cx * static_cast<double>(size.cy) * fps * 0.13)));
    Video(out.Get(), fps);
    constexpr auto encoder = "这台电脑没有可用的视频编码器，无法录屏。";
    Require(writer_->AddStream(out.Get(), &video_), encoder);
    Require(api.media_type(&in), encoder);
    in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    in->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    in->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(size.cx));
    Video(in.Get(), fps);
    Require(writer_->SetInputMediaType(video_, in.Get(), nullptr), encoder);
    if (sound) {
      ComPtr<IMFMediaType> aac, pcm;
      constexpr auto message = "这台电脑没有可用的声音编码器，请关闭声音后再录。";
      Require(api.media_type(&aac), message);
      Audio(aac.Get(), MFAudioFormat_AAC);
      aac->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 16000);
      Require(writer_->AddStream(aac.Get(), &audio_), message);
      Require(api.media_type(&pcm), message);
      Audio(pcm.Get(), MFAudioFormat_PCM);
      pcm->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, kChannels * 2);
      pcm->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, kRate * kChannels * 2);
      Require(writer_->SetInputMediaType(audio_, pcm.Get(), nullptr), message);
    }
    Require(writer_->BeginWriting(), encoder);
  }
  void Frame(const std::vector<std::uint32_t>& pixels, std::int64_t time, std::int64_t duration) {
    const auto bytes = static_cast<DWORD>(size_.cx * size_.cy * 3 / 2);
    Write(video_, bytes, time, duration, [&](BYTE* data) { effects::ToNv12(pixels.data(), size_.cx, size_.cy, data); });
  }
  void Sound(const std::vector<int>& mixed, std::int64_t first_sample) {
    const auto frames = static_cast<std::int64_t>(mixed.size() / kChannels);
    Write(audio_, static_cast<DWORD>(mixed.size() * 2), first_sample * kSecond / kRate, frames * kSecond / kRate, [&](BYTE* data) {
      auto* out = reinterpret_cast<std::int16_t*>(data);
      for (const auto value : mixed) *out++ = static_cast<std::int16_t>(std::clamp(value, -32768, 32767));
    });
  }
  void Finish() { Require(writer_->Finalize(), "录屏没有正常结束"); }

 private:
  void Video(IMFMediaType* type, int fps) const {
    type->SetUINT64(MF_MT_FRAME_SIZE, static_cast<UINT64>(size_.cx) << 32 | static_cast<UINT64>(size_.cy));
    type->SetUINT64(MF_MT_FRAME_RATE, static_cast<UINT64>(fps) << 32 | 1U);
    type->SetUINT64(MF_MT_PIXEL_ASPECT_RATIO, 1ULL << 32 | 1U);
    type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    type->SetUINT32(MF_MT_YUV_MATRIX, effects::HighDefinition(size_.cx, size_.cy) ? MFVideoTransferMatrix_BT709 : MFVideoTransferMatrix_BT601);
    type->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
    type->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
    type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
  }
  static void Audio(IMFMediaType* type, const GUID& format) {
    type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    type->SetGUID(MF_MT_SUBTYPE, format);
    type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, kRate);
    type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, kChannels);
    type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
  }
  template <class Fill>
  void Write(DWORD stream, DWORD bytes, std::int64_t time, std::int64_t duration, Fill fill) {
    constexpr auto message = "视频写入中断";
    ComPtr<IMFMediaBuffer> buffer;
    ComPtr<IMFSample> sample;
    BYTE* data = nullptr;
    Require(api_.memory(bytes, &buffer), message);
    Require(buffer->Lock(&data, nullptr, nullptr), message);
    fill(data);
    buffer->Unlock();
    buffer->SetCurrentLength(bytes);
    Require(api_.sample(&sample), message);
    sample->AddBuffer(buffer.Get());
    sample->SetSampleTime(time);
    sample->SetSampleDuration(duration);
    Require(writer_->WriteSample(stream, sample.Get()), message);
  }
  const MediaFoundation& api_;
  SIZE size_;
  ComPtr<IMFSinkWriter> writer_;
  DWORD video_ = 0, audio_ = 0;
};
struct Bitmap {
  HDC dc = CreateCompatibleDC(nullptr);
  HBITMAP bitmap = nullptr;
  HGDIOBJ old = nullptr;
  std::uint32_t* pixels = nullptr;
  Bitmap(int width, int height) {
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&pixels), nullptr, 0);
    if (!bitmap) { if (dc) DeleteDC(dc); throw Failure("内存不足，无法录屏。"); }
    old = SelectObject(dc, bitmap);
  }
  Bitmap(const Bitmap&) = delete;
  Bitmap& operator=(const Bitmap&) = delete;
  ~Bitmap() { SelectObject(dc, old); DeleteObject(bitmap); DeleteDC(dc); }
};
bool GrabScreen(HDC target, RECT area) {
  const auto screen = GetDC(nullptr);
  const bool ok = screen && BitBlt(target, 0, 0, area.right - area.left, area.bottom - area.top, screen, area.left, area.top,
      SRCCOPY | CAPTUREBLT);
  if (screen) ReleaseDC(nullptr, screen);
  if (!ok) return false;  // the lock screen or a protected desktop
  CURSORINFO cursor{sizeof(cursor)};
  if (GetCursorInfo(&cursor) && (cursor.flags & CURSOR_SHOWING)) {
    ICONINFO icon{};
    if (GetIconInfo(cursor.hCursor, &icon)) {
      DrawIconEx(target, cursor.ptScreenPos.x - area.left - static_cast<int>(icon.xHotspot),
          cursor.ptScreenPos.y - area.top - static_cast<int>(icon.yHotspot), cursor.hCursor, 0, 0, 0, nullptr, DI_NORMAL | DI_DEFAULTSIZE);
      if (icon.hbmColor) DeleteObject(icon.hbmColor);
      if (icon.hbmMask) DeleteObject(icon.hbmMask);
    }
  }
  return true;
}
std::int64_t Now() {
  static const std::int64_t frequency = [] { LARGE_INTEGER value{}; QueryPerformanceFrequency(&value); return value.QuadPart; }();
  LARGE_INTEGER value{};
  QueryPerformanceCounter(&value);
  return value.QuadPart / frequency * kSecond + value.QuadPart % frequency * kSecond / frequency;
}
}  // namespace

SIZE RecordingSize(int width, int height, int max_height) {
  if (height > max_height) {
    width = MulDiv(width, max_height, height);
    height = max_height;
  }
  // Below this the encoder of Windows refuses the size.
  return {(std::max)(48, width / 2 * 2), (std::max)(48, height / 2 * 2)};
}
std::string RecordingEnd(const std::string& cause, bool saved) {
  return cause + (saved ? "，已保存前面录下的内容。" : "，这段录屏没有保存。");
}
Recorder::~Recorder() {
  stop_ = true;
  if (thread_.joinable()) thread_.join();
}
void Recorder::Start(RECT area, std::filesystem::path file, RecordingOptions options, Source source) {
  if (thread_.joinable()) throw std::runtime_error("已经在录屏。");
  if (area.right - area.left < 16 || area.bottom - area.top < 16) throw std::runtime_error("录屏区域太小。");
  stop_ = paused_ = usable_ = false;
  elapsed_ = 0;
  state_ = State::kRunning;
  thread_ = std::thread([this, area, file = std::move(file), options, source = std::move(source)] { Run(area, file, options, source); });
}
void Recorder::Pause(bool paused) {
  paused_ = paused;
  if (state_ == State::kRunning || state_ == State::kPaused) state_ = paused ? State::kPaused : State::kRunning;
}
void Recorder::Stop() { stop_ = true; }
bool Recorder::Finished() const { return state_ == State::kFinished || state_ == State::kFailed; }
std::string Recorder::Error() const { std::lock_guard lock(mutex_); return error_; }
CaptureImage Recorder::FirstFrame() const { std::lock_guard lock(mutex_); return first_; }
void Recorder::Run(RECT area, std::filesystem::path file, RecordingOptions options, Source source) {
  const auto com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  std::string error, cause;
  bool ending = false;
  try {
    const int width = area.right - area.left, height = area.bottom - area.top;
    const auto size = RecordingSize(width, height, options.max_height);
    const MediaFoundation api;
    std::vector<std::unique_ptr<AudioInput>> inputs;
    if (options.system_audio) inputs.push_back(std::make_unique<AudioInput>(true));
    if (options.microphone) inputs.push_back(std::make_unique<AudioInput>(false));
    Writer writer(api, file, size, options.fps, !inputs.empty());
    Bitmap full(width, height), scaled(size.cx, size.cy);
    const auto count = static_cast<std::size_t>(size.cx) * static_cast<std::size_t>(size.cy);
    std::vector<std::uint32_t> raw, frame(count, 0xff000000U);
    const auto step = kSecond / options.fps;
    std::int64_t started = Now(), paused_at = 0, idle = 0, samples = 0, written = -1, checked = 0;
    try {
      for (;;) {
        const bool stopping = stop_;
        if (paused_ && !stopping) {
          if (!paused_at) paused_at = Now();
          for (auto& input : inputs) { input->Read(false); input->Clear(); }
          Sleep(20);
          continue;
        }
        if (paused_at) { idle += Now() - paused_at; paused_at = 0; }
        const auto time = Now() - started - idle;
        elapsed_ = time;
        const auto index = time / step;
        if (index > written) {
          bool ok = false;
          if (source) {
            ok = source(raw) && raw.size() == static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
            if (ok) memcpy(full.pixels, raw.data(), raw.size() * 4);
          } else ok = GrabScreen(full.dc, area);
          if (ok) {
            SetStretchBltMode(scaled.dc, HALFTONE);
            SetBrushOrgEx(scaled.dc, 0, 0, nullptr);
            if (size.cx == width && size.cy == height) BitBlt(scaled.dc, 0, 0, width, height, full.dc, 0, 0, SRCCOPY);
            else StretchBlt(scaled.dc, 0, 0, size.cx, size.cy, full.dc, 0, 0, width, height, SRCCOPY);
            GdiFlush();
            memcpy(frame.data(), scaled.pixels, count * 4);
          }  // else the last picture stays, so that sound and time go on
          writer.Frame(frame, index * step, step);
          written = index;
          if (!usable_) {
            std::lock_guard lock(mutex_);
            first_ = {size.cx, size.cy, frame};
            for (auto& pixel : first_.pixels) pixel |= 0xff000000U;
            usable_ = true;
          }
        }
        if (!inputs.empty()) {
          for (auto& input : inputs) input->Read(true);
          // A tenth of a second behind, so that late packets still arrive in time.
          const auto wanted = (stopping ? time : time - kSecond / 10) * kRate / kSecond;
          if (wanted - samples >= kRate / 50 || (stopping && wanted > samples)) {
            std::vector<int> mixed(static_cast<std::size_t>(wanted - samples) * kChannels);
            for (auto& input : inputs) input->Mix(mixed);
            writer.Sound(mixed, samples);
            samples = wanted;
          }
        }
        if (stopping) break;
        if (time - checked > kSecond) {
          checked = time;
          ULARGE_INTEGER free{};
          if (GetDiskFreeSpaceExW(file.parent_path().c_str(), &free, nullptr, nullptr) &&
              free.QuadPart < options.minimum_free_bytes)
            throw Failure("磁盘空间不足");
        }
        const auto rest = (written + 1) * step - (Now() - started - idle);
        if (rest > 0) Sleep(static_cast<DWORD>((std::min)(rest, step) / 10000));
      }
    } catch (const Failure& e) {
      cause = e.what();
    } catch (const std::exception&) {
      cause = "录屏意外中断";
    }
    ending = true;
    writer.Finish();
  } catch (const std::exception& e) {
    // Closed by now. Only a file with its end can be played.
    usable_ = usable_ && VideoSeconds(file);
    if (!ending) error = e.what();
    else if (cause.empty()) cause = e.what();
  }
  if (!cause.empty()) error = RecordingEnd(cause, usable_);
  if (SUCCEEDED(com)) CoUninitialize();
  {
    std::lock_guard lock(mutex_);
    error_ = error;
  }
  state_ = usable_ ? State::kFinished : State::kFailed;
}
}  // namespace rimes::windows::peripherals
