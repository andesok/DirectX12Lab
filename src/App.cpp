#include "../headers/App.h"

#include <filesystem>
#include <cfloat>
#include <stdexcept>
#include <random>
#include <chrono>
#include <cstdio>

App::App(HINSTANCE hInstance)
    : D3DApp(hInstance)
{}

App::~App()
{}

void App::BuildSampler()
{
    D3D12_DESCRIPTOR_HEAP_DESC samplerHeapDesc = {};
    samplerHeapDesc.NumDescriptors = 1;
    samplerHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
    samplerHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    ThrowIfFailed(md3dDevice->CreateDescriptorHeap(&samplerHeapDesc, IID_PPV_ARGS(&mSamplerHeap)));

    D3D12_SAMPLER_DESC samplerDesc = {};
    samplerDesc.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    samplerDesc.AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    samplerDesc.AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    samplerDesc.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    samplerDesc.MinLOD = 0;
    samplerDesc.MaxLOD = D3D12_FLOAT32_MAX;
    samplerDesc.MipLODBias = 0.0f;
    samplerDesc.MaxAnisotropy = 1;
    samplerDesc.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;

    md3dDevice->CreateSampler(&samplerDesc, mSamplerHeap->GetCPUDescriptorHandleForHeapStart());
}

bool App::Initialize()
{
    if (!D3DApp::Initialize()) return false;

    ThrowIfFailed(mCommandList->Reset(mDirectCmdListAlloc.Get(), nullptr));

    BuildModelGeometry("Models/Sponza/sponza.obj", "Models/Sponza/");
    BuildSceneObjects();      
    BuildDescriptorHeaps();
    BuildConstantBuffers();
    BuildShadowResources();   
    mPassCB = std::make_unique<UploadBuffer<PassConstants>>(md3dDevice.Get(), 1, true);
    mTessCB = std::make_unique<UploadBuffer<TessellationConstants>>(md3dDevice.Get(), 1, true);

    const UINT maxLights = 256;
    mLightBuffer = std::make_unique<UploadBuffer<Light>>(
        md3dDevice.Get(), maxLights, false);
    mLightBufferSize = maxLights;

    mPassCB = std::make_unique<UploadBuffer<PassConstants>>(md3dDevice.Get(), 1, true);

    Light dirLight;
    dirLight.Type = LIGHT_TYPE_DIRECTIONAL;
    dirLight.Strength = { 5.0f, 5.0f, 5.0f };
    dirLight.Direction = { 0.0f, 0.0f, 0.0f };
    mLights.push_back(dirLight);
    mMainLight = &mLights.back();

    LoadAllTextures();

    DXGI_FORMAT gBufferFormats[3] = {
    DXGI_FORMAT_R8G8B8A8_UNORM,
    DXGI_FORMAT_R16G16B16A16_FLOAT,
    DXGI_FORMAT_R16G16B16A16_FLOAT
    };

    mGBuffer = std::make_unique<GBuffer>(md3dDevice.Get(), mClientWidth, mClientHeight);
    mGBuffer->BuildResources();

    mRenderSystem = std::make_unique<RenderingSystem>(
        md3dDevice.Get(),
        gBufferFormats,
        mDepthStencilFormat,
        m4xMsaaState,
        m4xMsaaQuality
    );

    mRenderSystem->Initialize();
    mRenderSystem->SetGBuffer(mGBuffer.get());

    BuildPostProcess();
    BuildTerrain();     
    UINT cbvSrvDescriptorSize = md3dDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    UINT rtvDescriptorSize = md3dDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    int gBufferSrvOffset = 2;
    int gBufferRtvOffset = 2;
    CD3DX12_CPU_DESCRIPTOR_HANDLE hCpuSrv(
        mCbvHeap->GetCPUDescriptorHandleForHeapStart(),
        gBufferSrvOffset,
        cbvSrvDescriptorSize);
    CD3DX12_GPU_DESCRIPTOR_HANDLE hGpuSrv(
        mCbvHeap->GetGPUDescriptorHandleForHeapStart(),
        gBufferSrvOffset,
        cbvSrvDescriptorSize);
    CD3DX12_CPU_DESCRIPTOR_HANDLE hCpuRtv(
        mRtvHeap->GetCPUDescriptorHandleForHeapStart(),
        gBufferRtvOffset,
        rtvDescriptorSize);

    mGBuffer->BuildDescriptors(hCpuSrv, hGpuSrv, hCpuRtv);

    for (UINT i = 0; i < SwapChainBufferCount; i++)
    {
        ComPtr<ID3D12Resource> backBuffer;
        ThrowIfFailed(mSwapChain->GetBuffer(i, IID_PPV_ARGS(&backBuffer)));

        CD3DX12_CPU_DESCRIPTOR_HANDLE rtvHandle(
            mRtvHeap->GetCPUDescriptorHandleForHeapStart(),
            i,
            mRtvDescriptorSize);

        md3dDevice->CreateRenderTargetView(backBuffer.Get(), nullptr, rtvHandle);
    }

    BuildSampler();

    mCamera = std::make_unique<Camera>();

    mRadius = mSceneRadius * 2.0f;
    if (mRadius < 5.0f)
    {
        mRadius = 5.0f;
    }
    const float x = mSceneCenter.x + mRadius * sinf(mPhi) * cosf(mTheta);
    const float z = mSceneCenter.z + mRadius * sinf(mPhi) * sinf(mTheta);
    const float y = mSceneCenter.y + mRadius * cosf(mPhi);
    mCamera->SetPosition(x, y, z);
    const XMFLOAT3 cameraPosition = mCamera->GetPosition3f();
    mCamera->LookAt(XMLoadFloat3(&cameraPosition), XMLoadFloat3(&mSceneCenter), XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
    mCamera->SetLens(kCameraFovY, AspectRatio(), kCameraNear, mCameraFar);

    ThrowIfFailed(mCommandList->Close());
    ID3D12CommandList* cmdsLists[] = { mCommandList.Get() };
    mCommandQueue->ExecuteCommandLists(_countof(cmdsLists), cmdsLists);

    FlushCommandQueue();
    mTextureUploadKeepAlive.clear();
    mTerrain->ReleaseUploaders();
    return true;
}

void App::OnResize()
{
    D3DApp::OnResize();

    XMMATRIX P = XMMatrixPerspectiveFovLH(0.25f * MathHelper::Pi, AspectRatio(), 1.0f, 10000.0f);
    XMStoreFloat4x4(&mProj, P);

    if (mCamera)
    {
        mCamera->SetLens(kCameraFovY, AspectRatio(), kCameraNear, mCameraFar);
    }

        if (mPost)
    {
        mPost->OnResize((UINT)mClientWidth, (UINT)mClientHeight);
    }
}

void App::Update(const GameTimer& gt)
{
    if (!mCamera) return;
    float dt = gt.DeltaTime();
    float speed = 1000.0f * dt;
    if (d3dUtil::IsKeyDown(VK_SHIFT)) speed *= 6.0f;   
    DirectX::XMVECTOR look = mCamera->GetLook();
    DirectX::XMVECTOR right = mCamera->GetRight();
    DirectX::XMVECTOR up = DirectX::XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
    DirectX::XMFLOAT3 currentPos3f = mCamera->GetPosition3f();
    DirectX::XMVECTOR pos = DirectX::XMLoadFloat3(&currentPos3f);

    if (d3dUtil::IsKeyDown('W')) pos += look * speed;
    if (d3dUtil::IsKeyDown('S')) pos -= look * speed;
    if (d3dUtil::IsKeyDown('A')) pos -= right * speed;
    if (d3dUtil::IsKeyDown('D')) pos += right * speed;
    if (d3dUtil::IsKeyDown('E')) pos += up * speed;
    if (d3dUtil::IsKeyDown('Q')) pos -= up * speed;

    DirectX::XMFLOAT3 newPos;
    DirectX::XMStoreFloat3(&newPos, pos);
    mCamera->SetPosition(newPos);
    mCamera->UpdateViewMatrix();

    if (WasKeyPressed('C')) mFrustumCullingEnabled = !mFrustumCullingEnabled;
    if (WasKeyPressed('F')) mFreezeFrustum = !mFreezeFrustum;
    XMMATRIX view = mCamera->GetView();
    XMMATRIX proj = mCamera->GetProj();

    UpdateCulling(gt.TotalTime());

    if (WasKeyPressed('T')) mTerrainEnabled = !mTerrainEnabled;
    if (WasKeyPressed('L')) mTerrainDebugLod = !mTerrainDebugLod;
    if (WasKeyPressed('K')) mTerrainWireframe = !mTerrainWireframe;
    if (WasKeyPressed(VK_OEM_MINUS)) mTerrain->SetLodDistance(mTerrain->LodDistance() - 0.5f);
    if (WasKeyPressed(VK_OEM_PLUS))  mTerrain->SetLodDistance(mTerrain->LodDistance() + 0.5f);
    UpdateTerrain();

    if (WasKeyPressed('H')) mShadowsEnabled = !mShadowsEnabled;
    if (WasKeyPressed('V')) mShowCascades = !mShowCascades;
    if (WasKeyPressed('P')) mPcfRadius = (mPcfRadius + 1) % 4;
    if (WasKeyPressed(VK_OEM_4)) mCascadeLambda = (std::max)(0.0f, mCascadeLambda - 0.1f);
    if (WasKeyPressed(VK_OEM_6)) mCascadeLambda = (std::min)(1.0f, mCascadeLambda + 0.1f); 
    
    UpdateSun(dt);
    UpdateShadows();
    UpdatePostProcess();

    PassConstants passConstants;
    XMStoreFloat4x4(&passConstants.View, XMMatrixTranspose(view));
    XMStoreFloat4x4(&passConstants.Proj, XMMatrixTranspose(proj));
    XMStoreFloat4x4(&passConstants.ViewProj, XMMatrixTranspose(view * proj));
    passConstants.EyePosW = mCamera->GetPosition3f();
    passConstants.AmbientLight = mAmbientLight;
    passConstants.NumLights = (int)mLights.size();


    mPassCB->CopyData(0, passConstants);

    UINT lightCount = (UINT)mLights.size();
    if (lightCount > mLightBufferSize)
    {
        mLightBuffer = std::make_unique<UploadBuffer<Light>>(md3dDevice.Get(), lightCount, false);
        mLightBufferSize = lightCount;
    }

    for (UINT i = 0; i < lightCount; ++i)
    {
        mLightBuffer->CopyData(i, mLights[i]);
    }
}

void App::Draw(const GameTimer& gt)
{
    ThrowIfFailed(mDirectCmdListAlloc->Reset());
    ThrowIfFailed(mCommandList->Reset(mDirectCmdListAlloc.Get(), nullptr));

    if (mShadowsEnabled)
    {
        mShadowMap->TransitionToDepthWrite(mCommandList.Get());

        const UINT passCBSize = d3dUtil::CalcConstantBufferByteSize(sizeof(ShadowPassConstants));
        const D3D12_GPU_VIRTUAL_ADDRESS passCBBase = mShadowPassCB->Resource()->GetGPUVirtualAddress();

        for (UINT c = 0; c < kCascadeCount; ++c)
        {
            mRenderSystem->DrawShadowCascade(mCommandList.Get(),
                mShadowMap->Dsv(c),
                mShadowMap->Viewport(),
                mShadowMap->Scissor(),
                passCBBase + (UINT64)c * passCBSize,
                mShadowDrawLists[c].data(),
                (UINT)mShadowDrawLists[c].size());
        }

        mShadowMap->TransitionToShaderResource(mCommandList.Get());
    }

    mRenderSystem->BeginFrame(mCommandList.Get(), mScreenViewport, mScissorRect,mGBuffer.get(), DepthStencilView());

    ID3D12DescriptorHeap* heaps[] = { mCbvHeap.Get(), mSamplerHeap.Get() };
    mCommandList->SetDescriptorHeaps(_countof(heaps), heaps);

    UINT descriptorSize = md3dDevice->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

        mRenderSystem->DrawItems(mCommandList.Get(),
        mDrawList.data(), (UINT)mDrawList.size(),
        mCbvHeap.Get(), mSamplerHeap.Get());

        if (mTerrainEnabled)
        mTerrain->Draw(mCommandList.Get(), mTerrainWireframe);

    if (mEnableTessellation && mRenderSystem->GetTessellationPSO() && mTessCB)
    {
                XMFLOAT3 wellCenter = { 0.0f, 0.0f, 0.0f };
        XMFLOAT3 eyePos = mCamera->GetPosition3f();

        float distance = sqrt(
            pow(eyePos.x - wellCenter.x, 2) +
            pow(eyePos.y - wellCenter.y, 2) +
            pow(eyePos.z - wellCenter.z, 2));

        float minTess = 0.0f;
        float maxTess = 64.0f;
        float minDist = 10.0f;
        float maxDist = 500.0f;

        float tessFactor = maxTess - (distance - minDist) / (maxDist - minDist) * (maxTess - minTess);
        tessFactor = max(minTess, min(maxTess, tessFactor));

                XMMATRIX view = mCamera->GetView();
        XMMATRIX proj = mCamera->GetProj();
        XMMATRIX world = XMLoadFloat4x4(&mWorld);
        XMMATRIX worldViewProj = world * view * proj;
        XMMATRIX worldInvTranspose = XMMatrixTranspose(XMMatrixInverse(nullptr, world));

        TessellationConstants tessConstants;
        XMStoreFloat4x4(&tessConstants.WorldViewProj, XMMatrixTranspose(worldViewProj));
        XMStoreFloat4x4(&tessConstants.World, XMMatrixTranspose(world));
        XMStoreFloat4x4(&tessConstants.WorldInvTranspose, XMMatrixTranspose(worldInvTranspose));
        tessConstants.EyePosW = mCamera->GetPosition3f();
        tessConstants.TessellationFactor = tessFactor;
        tessConstants.DisplacementScale = 5.0f;

        mTessCB->CopyData(0, tessConstants);

                mCommandList->SetPipelineState(mRenderSystem->GetTessellationPSO());
        mCommandList->SetGraphicsRootSignature(mRenderSystem->GetTessellationRootSig());

                mCommandList->SetGraphicsRootConstantBufferView(0,
            mTessCB->Resource()->GetGPUVirtualAddress());

                                CD3DX12_GPU_DESCRIPTOR_HANDLE texHandle(
            mCbvHeap->GetGPUDescriptorHandleForHeapStart(),
            kTextureSrvBase,              descriptorSize);
        mCommandList->SetGraphicsRootDescriptorTable(1, texHandle);

                mCommandList->SetGraphicsRootDescriptorTable(2,
            mSamplerHeap->GetGPUDescriptorHandleForHeapStart());

                auto vbv = mGeo->VertexBufferView();
        auto ibv = mGeo->IndexBufferView();
        mCommandList->IASetVertexBuffers(0, 1, &vbv);
        mCommandList->IASetIndexBuffer(&ibv);
        mCommandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST);

                for (const auto& submeshInfo : mSubMeshInfos)
        {
            if (submeshInfo.name.find("Well") == std::string::npos) continue;

            auto& submesh = mGeo->DrawArgs[submeshInfo.name];
            mCommandList->DrawIndexedInstanced(
                submesh.IndexCount,
                1,
                submesh.StartIndexLocation,
                submesh.BaseVertexLocation,
                0);
        }
    }


            
        auto transition = CD3DX12_RESOURCE_BARRIER::Transition(
        CurrentBackBuffer(),
        D3D12_RESOURCE_STATE_PRESENT,
        D3D12_RESOURCE_STATE_RENDER_TARGET
    );

    mCommandList->ResourceBarrier(1, &transition);

        const float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };

    mCommandList->ClearRenderTargetView(
        CurrentBackBufferView(),
        black,
        0,
        nullptr
    );

        auto backBufferRtv = CurrentBackBufferView();

    mCommandList->OMSetRenderTargets(
        1,
        &backBufferRtv,
        TRUE,
        nullptr
    );

        mRenderSystem->EndFrame(
        mCommandList.Get(),
        mCbvHeap.Get(),
        mSamplerHeap.Get(),
        descriptorSize,
        mGBuffer.get(),
        mPassCB->Resource()->GetGPUVirtualAddress(),
        mLightBuffer->Resource()->GetGPUVirtualAddress(),
        (UINT)mLights.size(),
        mShadowMap->Srv(),
        mCascadeCB->Resource()->GetGPUVirtualAddress()
    );

        transition = CD3DX12_RESOURCE_BARRIER::Transition(
        CurrentBackBuffer(),
        D3D12_RESOURCE_STATE_RENDER_TARGET,
        D3D12_RESOURCE_STATE_PRESENT
    );

    mCommandList->ResourceBarrier(1, &transition);

    ThrowIfFailed(mCommandList->Close());

    ID3D12CommandList* cmdsLists[] = { mCommandList.Get() };
    mCommandQueue->ExecuteCommandLists(_countof(cmdsLists), cmdsLists);

    ThrowIfFailed(mSwapChain->Present(0, 0));
    mCurrBackBuffer = (mCurrBackBuffer + 1) % SwapChainBufferCount;
    FlushCommandQueue();
}

void App::OnMouseMove(WPARAM btnState, int x, int y)
{
    float dx = static_cast<float>(x - mLastMousePos.x);
    float dy = static_cast<float>(y - mLastMousePos.y);

    float sensitivity = 0.005f;

    if ((btnState & MK_LBUTTON) != 0)
    {
        mCamera->RotateY(dx * sensitivity);
        mCamera->Pitch(dy * sensitivity);
    }

    else if ((btnState & MK_RBUTTON) != 0)
    {
        float zoomSpeed = 5.0f;
        mCamera->Walk(dx * zoomSpeed);
    }

    mLastMousePos.x = x;
    mLastMousePos.y = y;
}

void App::BuildDescriptorHeaps()
{
    const UINT textureDescriptorCount = mUniqueTextureCount > 0 ? mUniqueTextureCount : 1;
        mParticleDescriptorBase = kTextureSrvBase + textureDescriptorCount;
        mPostSrvSlot = mParticleDescriptorBase + ParticleSystem::DescriptorCount;
        mTerrainSrvSlot = mPostSrvSlot + PostProcess::SrvCount;
    const UINT totalDescriptors = mTerrainSrvSlot + Terrain::SrvCount;

    D3D12_DESCRIPTOR_HEAP_DESC cbvHeapDesc;
    cbvHeapDesc.NumDescriptors = totalDescriptors;
    cbvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    cbvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    cbvHeapDesc.NodeMask = 0;
    ThrowIfFailed(md3dDevice->CreateDescriptorHeap(&cbvHeapDesc, IID_PPV_ARGS(&mCbvHeap)));

        D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc = {};
    rtvHeapDesc.NumDescriptors = 5;
    rtvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    ThrowIfFailed(md3dDevice->CreateDescriptorHeap(&rtvHeapDesc, IID_PPV_ARGS(&mRtvHeap)));
}

void App::BuildConstantBuffers()
{
        const UINT objectCount = (std::max)(1u, (UINT)mSceneObjects.size());
    mObjectCB = std::make_unique<UploadBuffer<ObjectConstants>>(md3dDevice.Get(), objectCount, true);

    UINT objCBByteSize = d3dUtil::CalcConstantBufferByteSize(sizeof(ObjectConstants));

    D3D12_GPU_VIRTUAL_ADDRESS cbAddress = mObjectCB->Resource()->GetGPUVirtualAddress();
        int boxCBufIndex = 0;
    cbAddress += boxCBufIndex * objCBByteSize;

    D3D12_CONSTANT_BUFFER_VIEW_DESC cbvDesc;
    cbvDesc.BufferLocation = cbAddress;
    cbvDesc.SizeInBytes = d3dUtil::CalcConstantBufferByteSize(sizeof(ObjectConstants));

    md3dDevice->CreateConstantBufferView(&cbvDesc, mCbvHeap->GetCPUDescriptorHandleForHeapStart());
}

void App::BuildModelGeometry(std::string modelPath, std::string baseDir)
{
    tinyobj::attrib_t attrib;
    std::vector<tinyobj::shape_t> shapes;
    std::vector<tinyobj::material_t> materials;
    std::string warning;
    std::string error;

    if (!tinyobj::LoadObj(&attrib, &shapes, &materials, &warning, &error,
        modelPath.c_str(), baseDir.c_str(), true))
    {
        throw std::runtime_error("Unable to load OBJ '" + modelPath + "': " + error);
    }

    if (!warning.empty())
    {
        OutputDebugStringA(warning.c_str());
    }

    XMFLOAT3 minimum = { FLT_MAX, FLT_MAX, FLT_MAX };
    XMFLOAT3 maximum = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
    const auto minimumOf = [](float left, float right) { return left < right ? left : right; };
    const auto maximumOf = [](float left, float right) { return left > right ? left : right; };
    for (size_t index = 0; index < attrib.vertices.size(); index += 3)
    {
        minimum.x = minimumOf(minimum.x, attrib.vertices[index]);
        minimum.y = minimumOf(minimum.y, attrib.vertices[index + 1]);
        minimum.z = minimumOf(minimum.z, attrib.vertices[index + 2]);
        maximum.x = maximumOf(maximum.x, attrib.vertices[index]);
        maximum.y = maximumOf(maximum.y, attrib.vertices[index + 1]);
        maximum.z = maximumOf(maximum.z, attrib.vertices[index + 2]);
    }
    mSceneCenter = {
        (minimum.x + maximum.x) * 0.5f,
        (minimum.y + maximum.y) * 0.5f,
        (minimum.z + maximum.z) * 0.5f };
    mSceneRadius = XMVectorGetX(XMVector3Length(XMLoadFloat3(&maximum) - XMLoadFloat3(&mSceneCenter)));
    mSceneMin = minimum;
    mSceneMax = maximum;

    auto texturePathFor = [&baseDir](const std::string& sourcePath)
        {
            if (sourcePath.empty())
            {
                return std::wstring();
            }

            std::filesystem::path path = std::filesystem::path(baseDir) / sourcePath;
            path.replace_extension(".dds");
            return path.wstring();
        };

    std::unordered_map<std::wstring, int> textureIndices;
    mSubMeshTextures.clear();
    std::vector<int> materialTextureIndices(materials.size(), 0);

    for (size_t materialIndex = 0; materialIndex < materials.size(); ++materialIndex)
    {
        const std::wstring texturePath = texturePathFor(materials[materialIndex].diffuse_texname);
        if (texturePath.empty())
        {
            continue;
        }

        const auto [iterator, inserted] = textureIndices.emplace(
            texturePath, static_cast<int>(mSubMeshTextures.size()));
        if (inserted)
        {
            SubMeshTextures textures;
            textures.albedoPath = texturePath;
            textures.arrayIndex = iterator->second;
            mSubMeshTextures.push_back(std::move(textures));
        }
        materialTextureIndices[materialIndex] = iterator->second;
    }

    if (mSubMeshTextures.empty())
    {
        throw std::runtime_error("OBJ does not contain a diffuse texture that can be loaded as DDS.");
    }

    mGeo = std::make_unique<MeshGeometry>();
    mGeo->Name = "Model";
    mSubMeshInfos.clear();

    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;

    auto appendSubmesh = [&](const std::string& name, int materialId,
        const std::vector<tinyobj::index_t>& faceIndices)
        {
            if (faceIndices.empty())
            {
                return;
            }

            const UINT startVertex = static_cast<UINT>(vertices.size());
            const UINT startIndex = static_cast<UINT>(indices.size());
            const int textureIndex = materialId >= 0 && materialId < static_cast<int>(materialTextureIndices.size())
                ? materialTextureIndices[materialId] : 0;

            for (const tinyobj::index_t& index : faceIndices)
            {
                Vertex vertex = {};
                if (index.vertex_index >= 0)
                {
                    vertex.Pos = {
                        attrib.vertices[3 * index.vertex_index],
                        attrib.vertices[3 * index.vertex_index + 1],
                        attrib.vertices[3 * index.vertex_index + 2] };
                }
                if (index.normal_index >= 0)
                {
                    vertex.Normal = {
                        attrib.normals[3 * index.normal_index],
                        attrib.normals[3 * index.normal_index + 1],
                        attrib.normals[3 * index.normal_index + 2] };
                }
                else
                {
                    vertex.Normal = { 0.0f, 1.0f, 0.0f };
                }
                if (index.texcoord_index >= 0)
                {
                    vertex.TexCoord = {
                        attrib.texcoords[2 * index.texcoord_index],
                        1.0f - attrib.texcoords[2 * index.texcoord_index + 1] };
                }
                vertex.Tangent = { 1.0f, 0.0f, 0.0f };
                vertex.TexIndex = static_cast<UINT>(textureIndex);
                vertices.push_back(vertex);
                indices.push_back(static_cast<UINT>(vertices.size() - 1));
            }

            const std::string uniqueName = name + "_" + std::to_string(mSubMeshInfos.size());

            SubmeshGeometry submesh;
            submesh.IndexCount = static_cast<UINT>(faceIndices.size());
            submesh.StartIndexLocation = startIndex;
            submesh.BaseVertexLocation = 0;
                        BoundingBox::CreateFromPoints(submesh.Bounds, faceIndices.size(),
                &vertices[startVertex].Pos, sizeof(Vertex));
            mGeo->DrawArgs[uniqueName] = submesh;

            SubMeshInfo info = {};
            info.name = uniqueName;
            info.indexCount = static_cast<UINT>(faceIndices.size());
            info.startIndex = startIndex;
            info.materialName = materialId >= 0 && materialId < static_cast<int>(materials.size())
                ? materials[materialId].name : "default";
            info.textureIndex = textureIndex;
            mSubMeshInfos.push_back(std::move(info));
        };

    for (size_t shapeIndex = 0; shapeIndex < shapes.size(); ++shapeIndex)
    {
        const tinyobj::mesh_t& mesh = shapes[shapeIndex].mesh;
        std::unordered_map<int, std::vector<tinyobj::index_t>> facesByMaterial;
        size_t indexOffset = 0;
        for (size_t faceIndex = 0; faceIndex < mesh.num_face_vertices.size(); ++faceIndex)
        {
            const int materialId = mesh.material_ids[faceIndex];
            const unsigned char faceVertexCount = mesh.num_face_vertices[faceIndex];
            auto& destination = facesByMaterial[materialId];
            for (unsigned char vertexIndex = 0; vertexIndex < faceVertexCount; ++vertexIndex)
            {
                destination.push_back(mesh.indices[indexOffset + vertexIndex]);
            }
            indexOffset += faceVertexCount;
        }

        const std::string baseName = shapes[shapeIndex].name.empty()
            ? "submesh" : shapes[shapeIndex].name;
        for (const auto& [materialId, faceIndices] : facesByMaterial)
        {
            appendSubmesh(baseName, materialId, faceIndices);
        }
    }

    const UINT vertexByteSize = static_cast<UINT>(vertices.size() * sizeof(Vertex));
    const UINT indexByteSize = static_cast<UINT>(indices.size() * sizeof(std::uint32_t));
    mGeo->VertexBufferGPU = d3dUtil::CreateDefaultBuffer(md3dDevice.Get(), mCommandList.Get(),
        vertices.data(), vertexByteSize, mGeo->VertexBufferUploader);
    mGeo->IndexBufferGPU = d3dUtil::CreateDefaultBuffer(md3dDevice.Get(), mCommandList.Get(),
        indices.data(), indexByteSize, mGeo->IndexBufferUploader);
    mGeo->VertexByteStride = sizeof(Vertex);
    mGeo->VertexBufferByteSize = vertexByteSize;
    mGeo->IndexFormat = DXGI_FORMAT_R32_UINT;
    mGeo->IndexBufferByteSize = indexByteSize;
    mUniqueTextureCount = static_cast<UINT>(mSubMeshTextures.size());
}

void App::LoadAllTextures()
{
    mTextures.clear();
    mTextures.reserve(mSubMeshTextures.size());

    const UINT descriptorSize = md3dDevice->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    for (UINT textureIndex = 0; textureIndex < mSubMeshTextures.size(); ++textureIndex)
    {
        MeshTexture texture;
        texture.Filename = mSubMeshTextures[textureIndex].albedoPath;
        const HRESULT result = CreateDDSTextureFromFile12(md3dDevice.Get(), mCommandList.Get(),
            texture.Filename.c_str(), texture.Resource, texture.UploadHeap);
        if (FAILED(result))
        {
            throw std::runtime_error("Unable to load DDS texture for OBJ material.");
        }

        D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Format = texture.Resource->GetDesc().Format;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Texture2D.MostDetailedMip = 0;
        srv.Texture2D.MipLevels = texture.Resource->GetDesc().MipLevels;
        srv.Texture2D.ResourceMinLODClamp = 0.0f;

        CD3DX12_CPU_DESCRIPTOR_HANDLE handle(
            mCbvHeap->GetCPUDescriptorHandleForHeapStart(),
            kTextureSrvBase + textureIndex,
            descriptorSize);
        md3dDevice->CreateShaderResourceView(texture.Resource.Get(), &srv, handle);
        mTextures.push_back(std::move(texture));
    }
}

bool App::WasKeyPressed(int vkey)
{
    const bool down = d3dUtil::IsKeyDown(vkey);
    const bool pressed = down && !mKeyWasDown[vkey & 0xFF];
    mKeyWasDown[vkey & 0xFF] = down;
    return pressed;
}

void App::BuildSceneObjects()
{
    mSceneObjects.clear();
    mSceneObjects.reserve(mSubMeshInfos.size() + kScatterCount);

    for (const SubMeshInfo& info : mSubMeshInfos)
    {
        const SubmeshGeometry& sm = mGeo->DrawArgs[info.name];

        SceneObject obj;
        obj.Mesh = mGeo.get();
        obj.IndexCount = sm.IndexCount;
        obj.StartIndexLocation = sm.StartIndexLocation;
        obj.BaseVertexLocation = sm.BaseVertexLocation;
        obj.SRVIndex = kTextureSrvBase + info.textureIndex;
        obj.World = MathHelper::Identity4x4();
        obj.Bounds = sm.Bounds;
        obj.IsWell = info.name.find("Well") != std::string::npos;
        mSceneObjects.push_back(obj);
    }

    std::vector<BoundingBox> bounds;
    bounds.reserve(mSceneObjects.size());
    for (const SceneObject& obj : mSceneObjects)
        bounds.push_back(obj.Bounds);

    const auto t0 = std::chrono::high_resolution_clock::now();
    mOctree.Build(bounds, 8, 16);
    const auto t1 = std::chrono::high_resolution_clock::now();

    const double buildMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    OutputDebugStringA(("Octree: objects=" + std::to_string(mSceneObjects.size()) +
        " nodes=" + std::to_string(mOctree.NodeCount()) +
        " build=" + std::to_string(buildMs) + " ms\n").c_str());

    mVisibleObjects.reserve(mSceneObjects.size());
    mDrawList.reserve(mSceneObjects.size());
}

void App::UpdateCulling(float totalTime)
{
    const XMMATRIX view = mCamera->GetView();
    const XMMATRIX proj = mCamera->GetProj();
    const XMMATRIX viewProj = view * proj;

    if (!mFreezeFrustum)
    {
        XMStoreFloat4x4(&mFrozenViewProj, viewProj);
        mFrozenEye = mCamera->GetPosition3f();       }

    const auto t0 = std::chrono::high_resolution_clock::now();

    mCullFrustum.ExtractFromViewProj(XMLoadFloat4x4(&mFrozenViewProj));
    mVisibleObjects.clear();
    mCullStats = {};

    const UINT total = (UINT)mSceneObjects.size();

    if (!mFrustumCullingEnabled)
    {
        for (UINT i = 0; i < total; ++i)
            mVisibleObjects.push_back(i);
        mCullStats.Visible = total;
    }
    else if (mUseOctree)
    {
        mOctree.Query(mCullFrustum, mVisibleObjects, mCullStats);
    }
    else
    {
        for (UINT i = 0; i < total; ++i)
        {
            ++mCullStats.ObjectTests;
            if (mCullFrustum.IsVisible(mSceneObjects[i].Bounds))
                mVisibleObjects.push_back(i);
        }
        mCullStats.Visible = (UINT)mVisibleObjects.size();
    }

    const auto t1 = std::chrono::high_resolution_clock::now();
    mCullTimeMs = std::chrono::duration<double, std::milli>(t1 - t0).count();

    const UINT cbByteSize = d3dUtil::CalcConstantBufferByteSize(sizeof(ObjectConstants));
    const D3D12_GPU_VIRTUAL_ADDRESS cbBase = mObjectCB->Resource()->GetGPUVirtualAddress();

    mDrawList.clear();
    UINT slot = 0;
    for (UINT idx : mVisibleObjects)
    {
        const SceneObject& obj = mSceneObjects[idx];
        if (mEnableTessellation && obj.IsWell)
            continue; 

        const XMMATRIX world = XMLoadFloat4x4(&obj.World);

        ObjectConstants c;
        XMStoreFloat4x4(&c.WorldViewProj, XMMatrixTranspose(world * viewProj));
        XMStoreFloat4x4(&c.World, XMMatrixTranspose(world));
        c.gTime = totalTime;
        mObjectCB->CopyData(slot, c);

        RenderItem item;
        item.Mesh = obj.Mesh;
        item.IndexCount = obj.IndexCount;
        item.StartIndexLocation = obj.StartIndexLocation;
        item.BaseVertexLocation = obj.BaseVertexLocation;
        item.SRVIndex = obj.SRVIndex;
        item.CBAddress = cbBase + (UINT64)slot * cbByteSize;
        mDrawList.push_back(item);

        ++slot;
    }

        wchar_t caption[256];
    swprintf_s(caption, L"HW4 | Culling[C]: %s | Octree[O]: %s | Freeze[F]: %s | Visible: %u/%u | NodeTests: %u | ObjTests: %u | Cull: %.3f ms",
        mFrustumCullingEnabled ? L"ON" : L"OFF",
        mUseOctree ? L"ON" : L"OFF",
        mFreezeFrustum ? L"ON" : L"OFF",
        mCullStats.Visible, total,
        mCullStats.NodeTests, mCullStats.ObjectTests,
        mCullTimeMs);
    mMainWndCaption = caption;
}


void App::BuildShadowResources()
{
    mShadowMap = std::make_unique<CascadedShadowMap>(
        md3dDevice.Get(),
        kShadowMapSize,
        kCascadeCount
    );

    const UINT descriptorSize =
        md3dDevice->GetDescriptorHandleIncrementSize(
            D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV
        );

    mShadowMap->BuildSrv(
        CD3DX12_CPU_DESCRIPTOR_HANDLE(
            mCbvHeap->GetCPUDescriptorHandleForHeapStart(),
            kShadowSrvSlot,
            descriptorSize
        ),
        CD3DX12_GPU_DESCRIPTOR_HANDLE(
            mCbvHeap->GetGPUDescriptorHandleForHeapStart(),
            kShadowSrvSlot,
            descriptorSize
        )
    );

    const UINT sceneObjectCount =
        static_cast<UINT>(mSceneObjects.size());

    const UINT terrainSlot = sceneObjectCount;

    const UINT objectCount = sceneObjectCount + 1;

    mShadowObjectCB =
        std::make_unique<UploadBuffer<ShadowObjectConstants>>(
            md3dDevice.Get(),
            objectCount,
            true
        );

    for (UINT i = 0; i < sceneObjectCount; ++i)
    {
        ShadowObjectConstants c = {};

        XMStoreFloat4x4(
            &c.World,
            XMMatrixTranspose(
                XMLoadFloat4x4(&mSceneObjects[i].World)
            )
        );

        mShadowObjectCB->CopyData(i, c);
    }

    ShadowObjectConstants terrainConstants = {};

    XMStoreFloat4x4(
        &terrainConstants.World,
        XMMatrixTranspose(XMMatrixIdentity())
    );

    mShadowObjectCB->CopyData(
        terrainSlot,
        terrainConstants
    );
    mShadowPassCB =
        std::make_unique<UploadBuffer<ShadowPassConstants>>(
            md3dDevice.Get(),
            kCascadeCount,
            true
        );

    mCascadeCB =
        std::make_unique<UploadBuffer<CascadeConstants>>(
            md3dDevice.Get(),
            1,
            true
        );

    for (auto& list : mShadowDrawLists)
    {
        list.reserve(objectCount);
    }

    mShadowCasters.reserve(sceneObjectCount);
}


void App::UpdateSun(float dt)
{
    const float rotSpeed = 0.8f * dt;
    if (d3dUtil::IsKeyDown(VK_LEFT))  mSunAzimuth -= rotSpeed;
    if (d3dUtil::IsKeyDown(VK_RIGHT)) mSunAzimuth += rotSpeed;
    if (d3dUtil::IsKeyDown(VK_UP))    mSunElevation += rotSpeed;
    if (d3dUtil::IsKeyDown(VK_DOWN))  mSunElevation -= rotSpeed;
    mSunElevation = (std::max)(0.15f, (std::min)(1.5f, mSunElevation));

        const float ce = cosf(mSunElevation);
    XMVECTOR dir = XMVector3Normalize(XMVectorSet(
        ce * cosf(mSunAzimuth), -sinf(mSunElevation), ce * sinf(mSunAzimuth), 0.0f));
    XMStoreFloat3(&mSunDir, dir);

    if (!mLights.empty())
        mLights[0].Direction = mSunDir;   }

void App::UpdateShadows()
{
    if (!mCamera || !mShadowMap)
        return;

    BoundingBox sceneBounds;

    BoundingBox::CreateFromPoints(
        sceneBounds,
        XMLoadFloat3(&mSceneMin),
        XMLoadFloat3(&mSceneMax)
    );

    if (mTerrainEnabled && mTerrain)
    {
        const BoundingBox terrainBounds =
            mTerrain->WorldBounds();

        BoundingBox mergedBounds;

        BoundingBox::CreateMerged(
            mergedBounds,
            sceneBounds,
            terrainBounds
        );

        sceneBounds = mergedBounds;
    }

    mShadowMap->UpdateCascades(
        mCamera->GetView(),
        kCameraFovY,
        AspectRatio(),
        kCameraNear,
        mShadowNear,
        mShadowFar,
        mCascadeLambda,
        mSunDir,
        sceneBounds
    );


    CascadeConstants cc;
    float splits[4] = { FLT_MAX, FLT_MAX, FLT_MAX, FLT_MAX };
    float texels[4] = { 0, 0, 0, 0 };

    const UINT objCBSize = d3dUtil::CalcConstantBufferByteSize(sizeof(ShadowObjectConstants));
    const D3D12_GPU_VIRTUAL_ADDRESS objCBBase = mShadowObjectCB->Resource()->GetGPUVirtualAddress();

    for (UINT c = 0; c < kCascadeCount; ++c)
    {
        const XMMATRIX lightViewProj = XMLoadFloat4x4(&mShadowMap->LightViewProj(c));

        ShadowPassConstants sp;
        XMStoreFloat4x4(&sp.LightViewProj, XMMatrixTranspose(lightViewProj));
        mShadowPassCB->CopyData(c, sp);

        cc.LightViewProj[c] = sp.LightViewProj;
        splits[c] = mShadowMap->SplitFar(c);
        texels[c] = mShadowMap->TexelWorldSize(c);

                mShadowDrawLists[c].clear();
        mShadowCasterCount[c] = 0;
        if (!mShadowsEnabled) continue;

        mShadowCasters.clear();
        if (!mFrustumCullingEnabled)
        {
            for (UINT i = 0; i < (UINT)mSceneObjects.size(); ++i)
                mShadowCasters.push_back(i);
        }
        else
        {
                        Frustum lightFrustum;
            lightFrustum.ExtractFromViewProj(lightViewProj);

            if (mUseOctree)
            {
                CullStats stats;
                mOctree.Query(lightFrustum, mShadowCasters, stats);
            }
            else
            {
                for (UINT i = 0; i < (UINT)mSceneObjects.size(); ++i)
                    if (lightFrustum.IsVisible(mSceneObjects[i].Bounds))
                        mShadowCasters.push_back(i);
            }
        }

        for (UINT idx : mShadowCasters)
        {
            const SceneObject& obj = mSceneObjects[idx];
            RenderItem item;
            item.Mesh = obj.Mesh;
            item.IndexCount = obj.IndexCount;
            item.StartIndexLocation = obj.StartIndexLocation;
            item.BaseVertexLocation = obj.BaseVertexLocation;
            item.CBAddress = objCBBase + (UINT64)idx * objCBSize;
            mShadowDrawLists[c].push_back(item);
        }
        if (mTerrainEnabled && mTerrain &&
            mTerrain->ShadowIndexCount() > 0)
        {
            RenderItem terrainItem = {};

            terrainItem.Mesh = mTerrain->ShadowMesh();
            terrainItem.IndexCount = mTerrain->ShadowIndexCount();

            terrainItem.StartIndexLocation = 0;
            terrainItem.BaseVertexLocation = 0;

            const UINT terrainSlot =
                static_cast<UINT>(mSceneObjects.size());

            terrainItem.CBAddress =
                objCBBase + UINT64(terrainSlot) * objCBSize;

            mShadowDrawLists[c].push_back(terrainItem);
        }
        mShadowCasterCount[c] = (UINT)mShadowDrawLists[c].size();
    }

        for (UINT c = kCascadeCount; c < 4; ++c)
        cc.LightViewProj[c] = MathHelper::Identity4x4();

    cc.SplitDepths = { splits[0], splits[1], splits[2], splits[3] };
    cc.TexelWorldSize = { texels[0], texels[1], texels[2], texels[3] };
    cc.LightDir = mSunDir;
    cc.ShadowTexelUV = 1.0f / (float)kShadowMapSize;
    cc.ShadowsEnabled = mShadowsEnabled ? 1 : 0;
    cc.PcfRadius = mPcfRadius;
    cc.ShowCascades = mShowCascades ? 1 : 0;
    cc.CascadeCount = (int)kCascadeCount;
    mCascadeCB->CopyData(0, cc);

        wchar_t buf[256];
    swprintf_s(buf, L" || Shadows[H]: %s | PCF[P]: %s | Lambda[ ]: %.1f | Cascades[V] | Casters: %u/%u/%u/%u | Splits: %.0f/%.0f/%.0f/%.0f",
        mShadowsEnabled ? L"ON" : L"OFF",
        mPcfRadius == 0 ? L"off" : (mPcfRadius == 1 ? L"3x3" : (mPcfRadius == 2 ? L"5x5" : L"7x7")),
        mCascadeLambda,
        mShadowCasterCount[0], mShadowCasterCount[1], mShadowCasterCount[2], mShadowCasterCount[3],
        splits[0], splits[1], splits[2], splits[3]);
    mMainWndCaption += buf;
}

void App::BuildParticles()
{
    const DXGI_FORMAT gBufferFormats[3] = {
        mGBuffer->GetFormat(0), mGBuffer->GetFormat(1), mGBuffer->GetFormat(2) };

    mParticles = std::make_unique<ParticleSystem>(md3dDevice.Get(), kMaxParticles,
        gBufferFormats, mDepthStencilFormat);
    mParticles->Initialize(mCommandList.Get());   
    const UINT descriptorSize = md3dDevice->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    mParticles->BuildDescriptors(
        CD3DX12_CPU_DESCRIPTOR_HANDLE(mCbvHeap->GetCPUDescriptorHandleForHeapStart(),
            mParticleDescriptorBase, descriptorSize),
        CD3DX12_GPU_DESCRIPTOR_HANDLE(mCbvHeap->GetGPUDescriptorHandleForHeapStart(),
            mParticleDescriptorBase, descriptorSize),
        descriptorSize);

    const float sceneHeight = mSceneMax.y - mSceneMin.y;
    const float fountainHeight = 0.45f * sceneHeight;
    const float gravity = 0.6f * sceneHeight;
    const float speed = sqrtf(2.0f * gravity * fountainHeight);

    mFountain.Position = { mSceneCenter.x, mSceneMin.y + 0.01f * sceneHeight, mSceneCenter.z };
    mFountain.FloorY = mSceneMin.y;
    mFountain.Gravity = gravity;
    mFountain.SpeedMin = 0.80f * speed;
    mFountain.SpeedMax = 1.00f * speed;
    mFountain.ConeAngle = 0.22f;
    mFountain.EmitterRadius = 0.006f * sceneHeight;
    mFountain.EmitRate = 25000.0f;
    mFountain.LifetimeMin = 3.0f;
    mFountain.LifetimeMax = 5.0f;
    mFountain.SizeMin = 0.0020f * sceneHeight;
    mFountain.SizeMax = 0.0040f * sceneHeight;
    mFountain.Bounce = 0.35f;
    mFountain.Enabled = true;
}

void App::UpdateParticles(float dt, float totalTime)
{
    if (!mParticles || !mCamera) return;

    mAliveParticles = mParticles->ReadAliveCount();

    XMFLOAT3 right, up, look;
    const XMVECTOR L = XMVector3Normalize(mCamera->GetLook());
    const XMVECTOR R = XMVector3Normalize(mCamera->GetRight());
    XMStoreFloat3(&look, L);
    XMStoreFloat3(&right, R);
    XMStoreFloat3(&up, XMVector3Normalize(XMVector3Cross(L, R)));

    const XMMATRIX viewProj = mCamera->GetView() * mCamera->GetProj();
    mParticles->Update(dt, totalTime, mFountain, viewProj, right, up, look);

    wchar_t buf[128];
    swprintf_s(buf, L" || Fountain[B]: %s | Particles: %u/%u",
        mFountain.Enabled ? L"ON" : L"OFF", mAliveParticles, kMaxParticles);
    mMainWndCaption += buf;
}

void App::BuildPostProcess()
{
    mPost = std::make_unique<PostProcess>(md3dDevice.Get(),
        (UINT)mClientWidth, (UINT)mClientHeight, mBackBufferFormat);

    const UINT descriptorSize = md3dDevice->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    mPost->BuildDescriptors(
        CD3DX12_CPU_DESCRIPTOR_HANDLE(mCbvHeap->GetCPUDescriptorHandleForHeapStart(), mPostSrvSlot, descriptorSize),
        CD3DX12_GPU_DESCRIPTOR_HANDLE(mCbvHeap->GetGPUDescriptorHandleForHeapStart(), mPostSrvSlot, descriptorSize),
        descriptorSize);
}

void App::UpdatePostProcess()
{
    if (!mPost || !mCamera) return;

    PostConstants pc;
    pc.EyePosW = mCamera->GetPosition3f();
    pc.DebugDepthRange = 2.0f * mSceneRadius;

        pc.BloomThreshold = 1.0f;
    pc.BloomKnee = 1.0f;
    pc.BloomIntensity = 10.0f;

        pc.ChromaticStrength = 0.006f;

    pc.DebugView = mPostDebugView;
    pc.BloomEnabled = mBloomEnabled ? 1 : 0;
    pc.ChromaticEnabled = mChromaticEnabled ? 1 : 0;
    mPost->SetConstants(pc);

    static const wchar_t* kViewNames[5] = { L"Final", L"Albedo", L"Normals", L"Distance", L"BloomOnly" };
    wchar_t buf[160];
    swprintf_s(buf, L" || Bloom[1]: %s | Chromatic[2]: %s | View[3]: %s",
        mBloomEnabled ? L"ON" : L"OFF",
        mChromaticEnabled ? L"ON" : L"OFF",
        kViewNames[mPostDebugView]);
    mMainWndCaption += buf;
}

void App::BuildTerrain()
{
    TerrainSettings s;
    s.Folder = L"Terrain/";
    s.ShaderPath = L"Shaders/terrain.hlsl";
    s.WorldSize = mSceneRadius * 12.0f;
    s.HeightScale = mSceneRadius * 1.5f;
    s.FlattenRadius = mSceneRadius * 0.0f;
    s.GridDim = 32;
    s.LodDistance = 4.0f;                      
        const XMFLOAT3 anchor = { mSceneCenter.x, mSceneMin.y, mSceneCenter.z };
    const DXGI_FORMAT rtvFormats[3] = {
        mGBuffer->GetFormat(0), mGBuffer->GetFormat(1), mGBuffer->GetFormat(2) };

    mTerrain = std::make_unique<Terrain>();
    mTerrain->Initialize(md3dDevice.Get(), mCommandList.Get(), s, anchor,
        rtvFormats, mDepthStencilFormat, false, 0);

    const UINT descriptorSize = md3dDevice->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    mTerrain->BuildSrvs(
        CD3DX12_CPU_DESCRIPTOR_HANDLE(mCbvHeap->GetCPUDescriptorHandleForHeapStart(), mTerrainSrvSlot, descriptorSize),
        CD3DX12_GPU_DESCRIPTOR_HANDLE(mCbvHeap->GetGPUDescriptorHandleForHeapStart(), mTerrainSrvSlot, descriptorSize),
        descriptorSize);

        mCameraFar = (std::max)(10000.0f, s.WorldSize * 1.5f);
}

void App::UpdateTerrain()
{
    if (!mTerrain || !mCamera) return;

                const XMMATRIX viewProj = mCamera->GetView() * mCamera->GetProj();
    mTerrain->Update(mFrozenEye, viewProj,
        mFrustumCullingEnabled ? &mCullFrustum : nullptr,
        mTerrainDebugLod);

    const TerrainSelectStats& st = mTerrain->Stats();

    std::wstring perLevel;
    for (UINT l = 0; l < mTerrain->LevelCount(); ++l)
        perLevel += L" " + std::to_wstring(st.PerLevel[l]);

    wchar_t buf[512];
    swprintf_s(buf, L"TERRAIN[T]: %s | LOD colors[L] | Wire[K] | LodDist[-/=]: %.1f | Draws: %u | Culled nodes: %u | Visited: %u | Per level (0=fine):%s | Select: %.3f ms || ",
        mTerrainEnabled ? L"ON" : L"OFF",
        mTerrain->LodDistance(),
        st.DrawCalls, st.NodesCulled, st.NodesVisited,
        perLevel.c_str(),
        mTerrain->SelectMs());
    mMainWndCaption = buf + mMainWndCaption;   }
