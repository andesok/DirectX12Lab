struct PSInput
{
    float4 PosH : SV_POSITION;
    float2 TexCoord : TEXCOORD;
};

Texture2D gAlbedoMap : register(t0);
Texture2D gNormalMap : register(t1);
Texture2D gPositionMap : register(t2);
SamplerState gSampler : register(s0);

struct Light
{
    float3 Strength;
    int Type;
    float3 Direction;
    float pad0;
    float3 Position;
    float Range;
    float SpotPower;
    float FalloffStart;
    float FalloffEnd;
    float pad1;
};

StructuredBuffer<Light> gLights : register(t3);

cbuffer cbPass : register(b0)
{
    float4x4 gView;
    float4x4 gProj;
    float4x4 gViewProj;
    float3 gEyePosW;
    float pad0;
    float4 gAmbientLight;
    int gNumLights;
    float pad1;
    float pad2;
    float pad3;
};

Texture2DArray<float> gShadowMap : register(t4);
SamplerComparisonState gShadowSamplerPCF : register(s1);
SamplerComparisonState gShadowSamplerPoint : register(s2);

cbuffer cbCascades : register(b1)
{
    float4x4 gLightViewProj[4];
    float4 gSplitDepths;
    float4 gTexelWorldSize;
    float3 gShadowLightDir;
    float gShadowTexelUV;
    int gShadowsEnabled;
    int gPcfRadius;
    int gShowCascades;
    int gCascadeCount;
};

static const float3 kCascadeColors[4] =
{
    float3(1.0f, 0.35f, 0.35f),
    float3(0.35f, 1.0f, 0.35f),
    float3(0.35f, 0.35f, 1.0f),
    float3(1.0f, 1.0f, 0.35f)
};

float SelectComponent(float4 v, int i)
{
    return i == 0 ? v.x : (i == 1 ? v.y : (i == 2 ? v.z : v.w));
}

int SelectCascade(float3 posW)
{
    float viewDepth = mul(float4(posW, 1.0f), gView).z;
    float4 passed = float4(viewDepth.xxxx > gSplitDepths);
    return (int)dot(passed, float4(1.0f, 1.0f, 1.0f, 1.0f));
}

float SampleShadow(float2 uv, float depth, int cascade)
{
    if (gPcfRadius <= 0)
        return gShadowMap.SampleCmpLevelZero(gShadowSamplerPoint, float3(uv, cascade), depth);

    float sum = 0.0f;
    float count = 0.0f;
    [loop]
    for (int y = -gPcfRadius; y <= gPcfRadius; ++y)
    {
        [loop]
        for (int x = -gPcfRadius; x <= gPcfRadius; ++x)
        {
            float2 offset = float2(x, y) * gShadowTexelUV;
            sum += gShadowMap.SampleCmpLevelZero(gShadowSamplerPCF, float3(uv + offset, cascade), depth);
            count += 1.0f;
        }
    }
    return sum / count;
}

float ComputeShadow(float3 posW, float3 N, int cascade)
{
    if (gShadowsEnabled == 0 || cascade >= gCascadeCount)
        return 1.0f;

    float ndotl = saturate(dot(N, -gShadowLightDir));
    float texelWorld = SelectComponent(gTexelWorldSize, cascade);
    float3 posOffset = posW + N * texelWorld * (0.5f + 1.5f * (1.0f - ndotl));

    float4 posL = mul(float4(posOffset, 1.0f), gLightViewProj[cascade]);
    posL.xyz /= posL.w;

    float2 uv = float2(posL.x * 0.5f + 0.5f, -posL.y * 0.5f + 0.5f);
    float depth = posL.z;

    if (any(uv < 0.0f) || any(uv > 1.0f) || depth > 1.0f)
        return 1.0f;

    return SampleShadow(uv, depth, cascade);
}

float Attenuation(float dist, float range, float falloffStart, float falloffEnd)
{
    if (dist > range)
        return 0.0f;

    float att = 1.0f - saturate((dist - falloffStart) / (falloffEnd - falloffStart));
    return att * att;
}

float3 ComputeDirectionalLight(Light L, float3 normal, float3 toEye, float3 albedo)
{
    float3 lightVec = -L.Direction;
    float ndotl = max(dot(lightVec, normal), 0.0f);
    
    float3 halfVec = normalize(lightVec + toEye);
    float spec = pow(max(dot(normal, halfVec), 0.0f), 64.0f);
    
    float3 diffuse = L.Strength * albedo * ndotl;
    float3 specular = L.Strength * spec * 0.5f;
    
    return diffuse + specular;
}

float3 ComputePointLight(Light L, float3 posW, float3 normal, float3 toEye, float3 albedo)
{
    float3 lightVec = L.Position - posW;
    float dist = length(lightVec);
    lightVec /= dist;
    
    float att = Attenuation(dist, L.Range, L.FalloffStart, L.FalloffEnd);
    if (att < 0.001f)
        return 0.0f;
    
    float ndotl = max(dot(lightVec, normal), 0.0f);
    float3 halfVec = normalize(lightVec + toEye);
    float spec = pow(max(dot(normal, halfVec), 0.0f), 64.0f);
    
    float3 diffuse = L.Strength * albedo * ndotl * att;
    float3 specular = L.Strength * spec * 0.5f * att;
    
    return diffuse + specular;
}

float3 ComputeSpotLight(Light L, float3 posW, float3 normal, float3 toEye, float3 albedo)
{
    float3 lightVec = L.Position - posW;
    float dist = length(lightVec);
    lightVec /= dist;
    
    float att = Attenuation(dist, L.Range, L.FalloffStart, L.FalloffEnd);
    if (att < 0.001f)
        return 0.0f;
    
    float spot = pow(max(dot(-lightVec, L.Direction), 0.0f), L.SpotPower);
    if (spot < 0.001f)
        return 0.0f;
    
    float ndotl = max(dot(lightVec, normal), 0.0f);
    float3 halfVec = normalize(lightVec + toEye);
    float spec = pow(max(dot(normal, halfVec), 0.0f), 64.0f);
    
    float3 diffuse = L.Strength * albedo * ndotl * att * spot;
    float3 specular = L.Strength * spec * 0.5f * att * spot;
    
    return diffuse + specular;
}


static const float PI = 3.14159265359f;

float RayleighPhase(float cosTheta)
{
    return 3.0f / (16.0f * PI) *
           (1.0f + cosTheta * cosTheta);
}

float MiePhase(float cosTheta, float g)
{
    float g2 = g * g;

    float denominator =
        pow(max(1.0f + g2 - 2.0f * g * cosTheta,
                0.0001f), 1.5f);

    return (1.0f - g2) /
           (4.0f * PI * denominator);
}

float3 ApplyAtmosphere(
    float3 sceneColor,
    float3 worldPos,
    float3 eyePos,
    float3 sunDirection,
    float3 sunColor)
{
    float3 ray = worldPos - eyePos;
    float distanceToObject = length(ray);

    if (distanceToObject < 0.0001f)
        return sceneColor;

    float3 viewDir = ray / distanceToObject;
    float3 toSun = normalize(-sunDirection);

    float cosTheta = dot(viewDir, toSun);

    float3 betaR = float3(
        0.000015f,
        0.000035f,
        0.000085f
    );

    float3 betaM = float3(
        0.00008f,
        0.00008f,
        0.00008f
    );

    float3 extinction = betaR + betaM;
    
    float3 transmittance =
        exp(-extinction * distanceToObject);

    float phaseR = RayleighPhase(cosTheta);
    float phaseM = MiePhase(cosTheta, 0.76f);

    float3 scattering =
        betaR * phaseR +
        betaM * phaseM;

    float3 inScattering =
        sunColor * scattering *
        (1.0f - transmittance) /
        max(extinction, float3(0.000001f, 0.000001f, 0.000001f));

    return sceneColor * transmittance
         + inScattering;
}



float4 main(PSInput input) : SV_Target
{
    float4 albedo = gAlbedoMap.Sample(gSampler, input.TexCoord);
    float4 normal = gNormalMap.Sample(gSampler, input.TexCoord);
    float4 position = gPositionMap.Sample(gSampler, input.TexCoord);
    
    if (position.w < 0.5f)
    {
        return float4(0, 0, 0, 1);
    }

    float3 N = normalize(normal.xyz * 2.0f - 1.0f);
    float3 posW = position.xyz;
    float3 V = normalize(gEyePosW - posW);

    float3 result = gAmbientLight.rgb * albedo.rgb;

    int cascade = SelectCascade(posW);
    float shadow = ComputeShadow(posW, N, cascade);
    
    for (int i = 0; i < gNumLights; i++)
    {
        Light L = gLights[i];
        
        if (L.Type == 0)
        {
            float s = (i == 0) ? shadow : 1.0f;
            result += s * ComputeDirectionalLight(L, N, V, albedo.rgb);
        }
        else if (L.Type == 1)
        {
            result += ComputePointLight(L, posW, N, V, albedo.rgb);
        }
        else if (L.Type == 2)
        {
            result += ComputeSpotLight(L, posW, N, V, albedo.rgb);
        }
    }

    if (gNumLights > 0)
    {
        result = ApplyAtmosphere(
        result,
        posW,
        gEyePosW,
        gLights[0].Direction,
        gLights[0].Strength
    );
    }
    
    result = result / (result + 1.0f);

    if (gShowCascades != 0 && cascade < gCascadeCount)
    {
        result *= kCascadeColors[cascade];
    }
    
    return float4(result, 1.0f);
}