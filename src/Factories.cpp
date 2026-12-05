#include <stdexcept>

#include <objbase.h>
#include <wrl.h>

#include "Factories.hpp"

using Microsoft::WRL::ComPtr;

IDWriteFactory5* dwrite_factory() {
    static ComPtr<IDWriteFactory5> factory = [] {
        ComPtr<IDWriteFactory5> f{};
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory5), &f))) {
            throw std::runtime_error{"Failed to create DWrite factory"};
        }
        return f;
    }();
    return factory.Get();
}

IWICImagingFactory* wic_factory() {
    static ComPtr<IWICImagingFactory> factory = [] {
        ComPtr<IWICImagingFactory> f{};
        auto hr = CoCreateInstance(CLSID_WICImagingFactory1, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));

        // Keep the MTA alive instead of initializing COM on the game's thread.
        if (hr == CO_E_NOTINITIALIZED) {
            CO_MTA_USAGE_COOKIE cookie{};
            if (SUCCEEDED(CoIncrementMTAUsage(&cookie))) {
                hr = CoCreateInstance(CLSID_WICImagingFactory1, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
            }
        }
        if (FAILED(hr)) {
            throw std::runtime_error{"Failed to create WIC factory"};
        }
        return f;
    }();
    return factory.Get();
}
