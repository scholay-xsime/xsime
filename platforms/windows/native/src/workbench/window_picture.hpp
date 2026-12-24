#pragma once
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <filesystem>
#include <stdexcept>

// Test support: a picture of a window as Windows draws it, for the artifacts.
namespace rimes::windows::workbench {
inline void SaveWindowPicture(HWND window, const std::filesystem::path& path) {
  using Microsoft::WRL::ComPtr;
  const auto need = [](bool ok) { if (!ok) throw std::runtime_error("window picture failed"); };
  RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
  RECT box{}; GetWindowRect(window, &box);
  const int width = box.right - box.left, height = box.bottom - box.top;
  const auto screen = GetDC(nullptr);
  const auto dc = CreateCompatibleDC(screen);
  const auto bitmap = CreateCompatibleBitmap(screen, width, height);
  const auto old = SelectObject(dc, bitmap);
  PrintWindow(window, dc, 2);  // PW_RENDERFULLCONTENT
  SelectObject(dc, old); DeleteDC(dc); ReleaseDC(nullptr, screen);
  std::filesystem::create_directories(path.parent_path());
  {
    ComPtr<IWICImagingFactory> factory; ComPtr<IWICBitmap> image; ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder; ComPtr<IWICBitmapFrameEncode> frame;
    need(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))));
    need(SUCCEEDED(factory->CreateBitmapFromHBITMAP(bitmap, nullptr, WICBitmapIgnoreAlpha, &image)));
    need(SUCCEEDED(factory->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)));
    need(SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
         SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)));
    need(SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
         SUCCEEDED(frame->WriteSource(image.Get(), nullptr)) && SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit()));
  }
  DeleteObject(bitmap);
}
}  // namespace rimes::windows::workbench
