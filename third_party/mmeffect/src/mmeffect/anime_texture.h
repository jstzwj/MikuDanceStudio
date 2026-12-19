#pragma once

#include <d3d9.h>
#include <d3dx9.h>
#include <wrl/client.h>
#include <memory>
#include <string>
#include <vector>

namespace mme {

struct AnimationTimeline {
    std::vector<double> starts;
    double duration = 0;
    unsigned plays = 0; // Zero repeats indefinitely.

    int frameAt(double time) const;
};

class AnimatedTexture {
public:
    virtual ~AnimatedTexture() = default;
    static std::unique_ptr<AnimatedTexture> load(IDirect3DDevice9* device, const std::string& path,
                                                 std::string& error);

    void setFrame(double time);
    int currentFrame() const { return frame_; }
    virtual IDirect3DBaseTexture9* texture() const { return upload_.Get(); }
    void onLostDevice();
    HRESULT onResetDevice(IDirect3DDevice9* device);

protected:
    using Texture = Microsoft::WRL::ComPtr<IDirect3DTexture9>;
    AnimationTimeline timeline_;
    UINT width_ = 0;
    UINT height_ = 0;

    virtual HRESULT createUpload(IDirect3DDevice9* device, IDirect3DTexture9** texture);
    virtual void drawFrame(unsigned index, IDirect3DTexture9* target) = 0;

private:
    Texture upload_;
    int frame_ = -1;
};

struct AnimationBinding {
    D3DXHANDLE param = nullptr;
    D3DXHANDLE seek = nullptr;
    double offset = 0;
    double speed = 1;
    std::unique_ptr<AnimatedTexture> animation;

    void bind(ID3DXEffect* effect, double timeline) const;
};

} // namespace mme
