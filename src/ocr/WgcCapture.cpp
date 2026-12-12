#include "ocr/WgcCapture.h"

#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi1_2.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <cstring>

using namespace winrt;
using namespace winrt::Windows::Graphics::Capture;
using namespace winrt::Windows::Graphics::DirectX;
using namespace winrt::Windows::Graphics::DirectX::Direct3D11;

namespace myasr::ocr {
namespace {
QRect toRect(const RECT& rect) {
    return QRect(rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top);
}
bool nearSize(QRect rect, int width, int height) {
    return std::abs(rect.width() - width) <= 2 && std::abs(rect.height() - height) <= 2;
}
struct DpiScope {
    DPI_AWARENESS_CONTEXT previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ~DpiScope() { if (previous) SetThreadDpiAwarenessContext(previous); }
};
}

struct WgcCapture::Impl {
    HWND target{};
    Frame deliver;
    Error report;
    struct Events {
        std::mutex mutex;
        std::condition_variable ready;
        bool stopping{}, notified{}, closed{};
    };
    std::shared_ptr<Events> events = std::make_shared<Events>();
    std::mutex mutex;
    QRect screenCrop, windowBounds;
    std::uint64_t geometry{};
    std::thread thread;

    Impl(HWND window, QRect crop, QRect bounds, std::uint64_t version, Frame frame, Error error)
        : target(window), deliver(std::move(frame)), report(std::move(error)),
          screenCrop(crop), windowBounds(bounds), geometry(version), thread([this] { run(); }) {}
    ~Impl() { stop(); }
    void stop() {
        {
            std::lock_guard lock(events->mutex);
            events->stopping = true;
            events->ready.notify_all();
        }
        if (thread.joinable()) thread.join();
    }
    void update(QRect crop, QRect bounds, std::uint64_t version) {
        std::lock_guard lock(mutex);
        screenCrop = crop;
        windowBounds = bounds;
        geometry = version;
    }
    void run() {
        try {
            winrt::init_apartment(apartment_type::multi_threaded);
            struct ApartmentReturn { ~ApartmentReturn() { winrt::uninit_apartment(); } } apartment;
            DpiScope aware;
            if (!GraphicsCaptureSession::IsSupported()) {
                report(QStringLiteral("当前系统不支持窗口捕获"), false);
                return;
            }
            com_ptr<ID3D11Device> nativeDevice;
            com_ptr<ID3D11DeviceContext> context;
            D3D_FEATURE_LEVEL level{};
            check_hresult(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                nativeDevice.put(), &level, context.put()));
            const auto dxgi = nativeDevice.as<IDXGIDevice>();
            com_ptr<::IInspectable> inspectable;
            check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgi.get(), inspectable.put()));
            const auto device = inspectable.as<IDirect3DDevice>();
            const auto factory = get_activation_factory<GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
            GraphicsCaptureItem item{nullptr};
            check_hresult(factory->CreateForWindow(target, guid_of<GraphicsCaptureItem>(),
                                                   put_abi(item)));
            auto size = item.Size();
            auto pool = Direct3D11CaptureFramePool::CreateFreeThreaded(
                device, DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, size);
            auto session = pool.CreateCaptureSession(item);
            const auto arrived = pool.FrameArrived([state=events](auto&&, auto&&) {
                std::lock_guard lock(state->mutex);
                state->notified = true;
                state->ready.notify_one();
            });
            const auto closed = item.Closed([state=events](auto&&, auto&&) {
                std::lock_guard lock(state->mutex);
                state->closed = true;
                state->ready.notify_one();
            });
            if (winrt::Windows::Foundation::Metadata::ApiInformation::IsPropertyPresent(
                    L"Windows.Graphics.Capture.GraphicsCaptureSession", L"IsCursorCaptureEnabled"))
                session.IsCursorCaptureEnabled(false);
            session.StartCapture();
            com_ptr<ID3D11Texture2D> staging;
            QSize stagingSize;
            for (;;) {
                {
                    std::unique_lock lock(events->mutex);
                    events->ready.wait_for(lock, std::chrono::milliseconds(250), [state=events] {
                        return state->stopping || state->notified || state->closed;
                    });
                    if (events->stopping) break;
                    if (events->closed) { lock.unlock(); report(QStringLiteral("目标窗口已关闭"), true); break; }
                    events->notified = false;
                }
                Direct3D11CaptureFrame current{nullptr};
                // Drain older frames while releasing each pool slot immediately.
                for (int i = 0; i < 4; ++i) {
                    auto next = pool.TryGetNextFrame();
                    if (!next) break;
                    if (current) current.Close();
                    current = std::move(next);
                }
                if (!current) continue;
                const auto content = current.ContentSize();
                if (content.Width <= 0 || content.Height <= 0) {
                    current.Close();
                    continue;
                }
                if (content.Width != size.Width || content.Height != size.Height) {
                    current.Close();
                    size = content;
                    pool.Recreate(device, DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, size);
                    continue;
                }
                QRect crop, frameBounds;
                std::uint64_t frameGeometry{};
                {
                    std::lock_guard lock(mutex);
                    crop = screenCrop;
                    frameBounds = windowBounds;
                    frameGeometry = geometry;
                }
                RECT actual{};
                if (!GetWindowRect(target, &actual) || toRect(actual) != frameBounds) {
                    current.Close();
                    continue;
                }
                // WGC's content dimensions determine which physical frame bounds
                // correspond to this window. Unknown geometry must not be guessed.
                if (!nearSize(frameBounds, content.Width, content.Height)) {
                    RECT extended{};
                    if (SUCCEEDED(DwmGetWindowAttribute(target, DWMWA_EXTENDED_FRAME_BOUNDS,
                                                       &extended, sizeof(extended))) &&
                        nearSize(toRect(extended), content.Width, content.Height))
                        frameBounds = toRect(extended);
                    else {
                        current.Close();
                        report(QStringLiteral("无法确认捕获画面的位置，请重新框选"), false);
                        break;
                    }
                }
                const QRect source = crop.translated(-frameBounds.topLeft());
                const QRect valid(0, 0, content.Width, content.Height);
                if (source.isEmpty() || !valid.contains(source)) {
                    current.Close();
                    report(QStringLiteral("捕获区域超出窗口，请重新框选"), false);
                    break;
                }
                auto access = current.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
                com_ptr<ID3D11Texture2D> texture;
                check_hresult(access->GetInterface(__uuidof(ID3D11Texture2D), texture.put_void()));
                if (!staging || stagingSize != source.size()) {
                    D3D11_TEXTURE2D_DESC desc{};
                    desc.Width = static_cast<UINT>(source.width());
                    desc.Height = static_cast<UINT>(source.height());
                    desc.MipLevels = desc.ArraySize = 1;
                    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                    desc.SampleDesc.Count = 1;
                    desc.Usage = D3D11_USAGE_STAGING;
                    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    staging = nullptr;
                    check_hresult(nativeDevice->CreateTexture2D(&desc, nullptr, staging.put()));
                    stagingSize = source.size();
                }
                const D3D11_BOX box{static_cast<UINT>(source.left()), static_cast<UINT>(source.top()), 0,
                                    static_cast<UINT>(source.left() + source.width()),
                                    static_cast<UINT>(source.top() + source.height()), 1};
                context->CopySubresourceRegion(staging.get(), 0, 0, 0, 0, texture.get(), 0, &box);
                current.Close();
                D3D11_MAPPED_SUBRESOURCE mapped{};
                check_hresult(context->Map(staging.get(), 0, D3D11_MAP_READ, 0, &mapped));
                QImage image(source.size(), QImage::Format_RGB32);
                if (!image.isNull()) {
                    for (int y = 0; y < image.height(); ++y)
                        std::memcpy(image.scanLine(y), static_cast<const char*>(mapped.pData) +
                                    static_cast<std::size_t>(y) * mapped.RowPitch,
                                    static_cast<std::size_t>(image.width()) * 4);
                }
                context->Unmap(staging.get(), 0);
                if (!image.isNull()) deliver(std::move(image), frameGeometry);
                {
                    std::unique_lock lock(events->mutex);
                    events->ready.wait_for(lock, std::chrono::milliseconds(65), [state=events] {
                        return state->stopping || state->closed;
                    });
                }
            }
            pool.FrameArrived(arrived);
            item.Closed(closed);
            session.Close();
            pool.Close();
        } catch (const hresult_error& error) {
            report(QStringLiteral("窗口捕获失败（0x%1）")
                       .arg(static_cast<unsigned>(error.code().value), 8, 16, QLatin1Char('0')), false);
        } catch (...) {
            report(QStringLiteral("窗口捕获失败"), false);
        }
    }
};

WgcCapture::WgcCapture(HWND target, QRect crop, QRect bounds, std::uint64_t geometry, Frame frame, Error error)
    : d(std::make_unique<Impl>(target, crop, bounds, geometry, std::move(frame), std::move(error))) {}
WgcCapture::~WgcCapture() = default;
void WgcCapture::setCrop(QRect crop, QRect bounds, std::uint64_t geometry) { d->update(crop, bounds, geometry); }
void WgcCapture::stop() { d->stop(); }
}
