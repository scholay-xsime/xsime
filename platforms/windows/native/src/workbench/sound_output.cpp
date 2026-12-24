#include "sound_output.hpp"

#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>

namespace rimes::windows::workbench {
using Microsoft::WRL::ComPtr;
namespace {
constexpr unsigned kChannels = 2;
struct Signal {
  HANDLE handle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  ~Signal() { if (handle) CloseHandle(handle); }
};
}  // namespace

SoundOutput::SoundOutput(Render render, State state) : render_(std::move(render)), state_(std::move(state)),
    thread_([this](std::stop_token stop) {
      const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
      SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
      bool reported = false;
      while (!stop.stop_requested()) {
        if (!Play(stop, reported) && !reported) { reported = true; state_(false); break; }
        for (int i = 0; i < 10 && !stop.stop_requested(); ++i) Sleep(30);
      }
      if (com) CoUninitialize();
    }) {}
SoundOutput::~SoundOutput() = default;

// True when it had played, however it ended.
bool SoundOutput::Play(const std::stop_token& stop, bool& reported) {
  ComPtr<IMMDeviceEnumerator> devices;
  ComPtr<IMMDevice> device;
  ComPtr<IAudioClient> client;
  ComPtr<IAudioRenderClient> output;
  const Signal ready;
  if (!ready.handle || FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices))) ||
      FAILED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &device)) ||
      FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(client.GetAddressOf())))) return false;
  WAVEFORMATEX format{WAVE_FORMAT_IEEE_FLOAT, kChannels, kRate, kRate * kChannels * 4, kChannels * 4, 32, 0};
  // The smallest buffer Windows gives a shared device: about 20 ms.
  constexpr DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
  UINT32 size = 0;
  if (FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 0, 0, &format, nullptr)) || FAILED(client->SetEventHandle(ready.handle)) ||
      FAILED(client->GetBufferSize(&size)) || FAILED(client->GetService(IID_PPV_ARGS(&output)))) return false;
  std::array<float, 512> left{}, right{};
  const auto fill = [&] {
    UINT32 waiting = 0;
    BYTE* data = nullptr;
    if (FAILED(client->GetCurrentPadding(&waiting))) return false;
    const UINT32 frames = size - waiting;
    if (!frames) return true;
    if (FAILED(output->GetBuffer(frames, &data))) return false;
    auto* samples = reinterpret_cast<float*>(data);
    for (UINT32 done = 0; done < frames;) {
      const auto part = (std::min)(static_cast<std::size_t>(frames - done), left.size());
      render_(left.data(), right.data(), part);
      for (std::size_t i = 0; i < part; ++i) { *samples++ = left[i]; *samples++ = right[i]; }
      done += static_cast<UINT32>(part);
    }
    return SUCCEEDED(output->ReleaseBuffer(frames, 0));
  };
  if (!fill() || FAILED(client->Start())) return false;
  if (!reported) { reported = true; state_(true); }
  while (!stop.stop_requested() && WaitForSingleObject(ready.handle, 500) == WAIT_OBJECT_0 && fill()) {}
  client->Stop();
  return true;
}
}  // namespace rimes::windows::workbench
