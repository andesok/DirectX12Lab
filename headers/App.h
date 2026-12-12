#pragma once

#include "../framework/d3dApp.h"
#include "../framework/MathHelper.h"
#include "../framework/UploadBuffer.h"
#include "../framework/DDSTextureLoader.h" 
#include "../framework/RenderingSystem.h" 
#include "../framework/GBuffer.h"
#include "../headers/Camera.h"
#include "../headers/LightData.h"
#include "../headers/Frustum.h"
#include "../headers/Octree.h"
#include "../headers/ShadowMap.h"
#include "../headers/ParticleSystem.h"
#include "../headers/PostProcess.h"
#include "../headers/Terrain.h"

#define NOMINMAX
#include <windows.h>
#include "../framework/tiny_obj_loader.h" 

using Microsoft::WRL::ComPtr;
using namespace DirectX;
using namespace DirectX::PackedVector;

static constexpr UINT kCBVSlot = 0;
static constexpr UINT kShadowSrvSlot = 1;    static constexpr UINT kGBufferSrvBase = 2;
static constexpr UINT kTextureSrvBase = 5;

struct MeshTexture
{
    std::string Name;
    std::wstring Filename;
    ComPtr<ID3D12Resource> Resource = nullptr;
    ComPtr<ID3D12Resource> UploadHeap = nullptr;
};

struct TessellationConstants
{
    DirectX::XMFLOAT4X4 WorldViewProj = MathHelper::Identity4x4();
    DirectX::XMFLOAT4X4 World = MathHelper::Identity4x4();
    DirectX::XMFLOAT4X4 WorldInvTranspose = MathHelper::Identity4x4();
    DirectX::XMFLOAT3 EyePosW = { 0.0f, 0.0f, 0.0f };
    float TessellationFactor = 16.0f;
    float DisplacementScale = 0.5f;
    float pad0 = 0.0f;
    float pad1 = 0.0f;
};

struct SubMeshTextures
{
    std::wstring albedoPath;
    std::wstring normalPath;
    std::wstring heightPath;
    int arrayIndex = -1;
};
struct SubMeshInfo {
    std::string name;
    UINT indexCount;
    UINT startIndex;
    std::string materialName;
    SubMeshTextures textures;
    int textureIndex;
};

struct Vertex
{
    XMFLOAT3 Pos;
    XMFLOAT3 Normal;
    XMFLOAT2 TexCoord;
    XMFLOAT3 Tangent;
    UINT TexIndex;
};

struct SceneObject
{
    MeshGeometry* Mesh = nullptr;
    UINT IndexCount = 0;
    UINT StartIndexLocation = 0;
    INT  BaseVertexLocation = 0;
    UINT SRVIndex = 0;
    XMFLOAT4X4 World = MathHelper::Identity4x4();
    BoundingBox Bounds;
    bool IsWell = false;
    bool IsScatter = false;
};

static constexpr UINT kCascadeCount = 4;
static constexpr UINT kShadowMapSize = 2048;
static constexpr float kCameraFovY = 0.785398163f;
static constexpr float kCameraNear = 1.0f;     
struct ShadowObjectConstants
{
    XMFLOAT4X4 World = MathHelper::Identity4x4();
};

struct ShadowPassConstants
{
    XMFLOAT4X4 LightViewProj = MathHelper::Identity4x4();
};

struct CascadeConstants
{
    XMFLOAT4X4 LightViewProj[4];
    XMFLOAT4 SplitDepths = { 0, 0, 0, 0 };
    XMFLOAT4 TexelWorldSize = { 0, 0, 0, 0 };
    XMFLOAT3 LightDir = { 0, -1, 0 };
    float ShadowTexelUV = 0.0f;
    int ShadowsEnabled = 1;
    int PcfRadius = 1;
    int ShowCascades = 0;
    int CascadeCount = kCascadeCount;
};

struct ObjectConstants
{
    XMFLOAT4X4 WorldViewProj = MathHelper::Identity4x4();
    XMFLOAT4X4 World = MathHelper::Identity4x4();
    float gTime = 0.0f;
    XMFLOAT3 padding;
};

class App : public D3DApp
{
public:
    App(HINSTANCE hInstance);
    App(const App& rhs) = delete;
    App& operator=(const App& rhs) = delete;
    ~App();

    virtual bool Initialize()override;

private:
    virtual void OnResize()override;
    virtual void Update(const GameTimer& gt)override;
    virtual void Draw(const GameTimer& gt)override;

    virtual void OnMouseMove(WPARAM btnState, int x, int y)override;

    void BuildDescriptorHeaps();
    void BuildConstantBuffers();
    void LoadAllTextures();
    void BuildSampler();

    void BuildModelGeometry(std::string modelPath, std::string baseDir);

    void BuildSceneObjects();
    void UpdateCulling(float totalTime);
    bool WasKeyPressed(int vkey);

    void BuildShadowResources();
    void UpdateSun(float dt);
    void UpdateShadows();

    void BuildParticles();
    void UpdateParticles(float dt, float totalTime);

private:
    std::unique_ptr<Camera> mCamera;
    ComPtr<ID3D12RootSignature> mRootSignature;
    ComPtr<ID3D12DescriptorHeap> mCbvHeap;
    ComPtr<ID3D12DescriptorHeap> mSrvHeap;
    ComPtr<ID3D12DescriptorHeap> mSamplerHeap;

    std::unique_ptr<UploadBuffer<PassConstants>> mPassCB;

    std::unique_ptr<UploadBuffer<ObjectConstants>> mObjectCB;

    std::unique_ptr<MeshGeometry> mGeo;

    std::vector<D3D12_INPUT_ELEMENT_DESC> mInputLayout;

    ComPtr<ID3D12PipelineState> mPSO;

    XMFLOAT4X4 mWorld = MathHelper::Identity4x4();
    XMFLOAT4X4 mView = MathHelper::Identity4x4();
    XMFLOAT4X4 mProj = MathHelper::Identity4x4();

    float mTheta = 1.5f * XM_PI;
    float mPhi = XM_PIDIV4;
    float mRadius = 5.0f;
    XMFLOAT3 mSceneCenter = { 0.0f, 0.0f, 0.0f };
    float mSceneRadius = 5.0f;
    bool mEnableTessellation = false;
    int mUniqueTextureCount = 0;

    POINT mLastMousePos;
    std::vector<SubMeshInfo> mSubMeshInfos;

    std::unique_ptr<RenderingSystem> mRenderSystem;
    std::unique_ptr<GBuffer> mGBuffer;

    std::vector<Light> mLights;

    Light* mMainLight = nullptr;

    std::unique_ptr<UploadBuffer<Light>> mLightBuffer;
    UINT mLightBufferSize = 0;

    int mDisplacementTexIndex = -1;
    std::unique_ptr<UploadBuffer<TessellationConstants>> mTessCB;

    DirectX::XMFLOAT4 mAmbientLight = { 0.3f, 0.3f, 0.3f, 1.0f };

    std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> mTextureUploadKeepAlive;
    std::vector<MeshTexture> mTextures;

    UINT mTextureCount = 0;
    UINT mTextureWidth = 0;
    UINT mTextureHeight = 0;
    DXGI_FORMAT mTextureFormat = DXGI_FORMAT_UNKNOWN;

    std::vector<SubMeshTextures> mSubMeshTextures;
    ComPtr<ID3D12Resource> mAlbedoArray;
    ComPtr<ID3D12Resource> mNormalArray;
    ComPtr<ID3D12Resource> mHeightArray;

    static constexpr UINT kScatterCount = 5000;   
    XMFLOAT3 mSceneMin = { 0.0f, 0.0f, 0.0f };
    XMFLOAT3 mSceneMax = { 0.0f, 0.0f, 0.0f };

    std::unique_ptr<MeshGeometry> mScatterGeo;
    std::vector<SceneObject> mSceneObjects;
    std::vector<UINT> mVisibleObjects;std::vector<RenderItem> mDrawList;

    Octree mOctree;
    Frustum mCullFrustum;
    CullStats mCullStats;
    double mCullTimeMs = 0.0;

    bool mFrustumCullingEnabled = true;
    bool mUseOctree = true;
    bool mFreezeFrustum = false;
    XMFLOAT4X4 mFrozenViewProj = MathHelper::Identity4x4();

    bool mKeyWasDown[256] = {};

    void BuildPostProcess();
    void UpdatePostProcess();

    std::unique_ptr<PostProcess> mPost;
    UINT mPostSrvSlot = 0;
    bool mBloomEnabled = false;
    bool mChromaticEnabled = false;
    int  mPostDebugView = 0;

    std::unique_ptr<CascadedShadowMap> mShadowMap;
    std::unique_ptr<UploadBuffer<ShadowObjectConstants>> mShadowObjectCB;
    std::unique_ptr<UploadBuffer<ShadowPassConstants>> mShadowPassCB;
    std::unique_ptr<UploadBuffer<CascadeConstants>> mCascadeCB;

    std::vector<RenderItem> mShadowDrawLists[kCascadeCount];
    std::vector<UINT> mShadowCasters;
    UINT mShadowCasterCount[kCascadeCount] = {};

    bool  mShadowsEnabled = true;
    bool  mShowCascades = false;
    int   mPcfRadius = 1;
    float mCascadeLambda = 0.75f;
    float mShadowNear = 5.0f;
    float mShadowFar = 10000.0f;

    float mSunAzimuth = 0.3f;
    float mSunElevation = 1.2f;
    XMFLOAT3 mSunDir = { 0.0f, -1.0f, 0.0f };

    static constexpr UINT kMaxParticles = 200000;
    std::unique_ptr<ParticleSystem> mParticles;
    FountainSettings mFountain;
    UINT mParticleDescriptorBase = 0;
    UINT mAliveParticles = 0;

    void BuildTerrain();
    void UpdateTerrain();

    std::unique_ptr<Terrain> mTerrain;
    UINT mTerrainSrvSlot = 0;
    bool mTerrainEnabled = true;
    bool mTerrainDebugLod = false;
    bool mTerrainWireframe = false;
    XMFLOAT3 mFrozenEye = { 0.0f, 0.0f, 0.0f };
    float mCameraFar = 10000.0f;
};