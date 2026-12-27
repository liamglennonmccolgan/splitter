#include "splitter/render/Components3D.hpp"

#include "splitter/render/Animation.hpp"

#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/Transform.hpp"

namespace splitter {

void registerRender3DComponents(ComponentRegistry& registry) {
    registry.add<Label3D>("Label3D")
        .field("text", &Label3D::text)
        .field("key", &Label3D::key)
        .field("font", &Label3D::font)
        .field("size", &Label3D::size)
        .field("color", &Label3D::color)
        .field("align", &Label3D::align)
        .field("wrapWidth", &Label3D::wrapWidth)
        .field("offset", &Label3D::offset)
        .field("pivot", &Label3D::pivot)
        .field("maxDistance", &Label3D::maxDistance)
        .field("layer", &Label3D::layer);
    registry.add<MeshRenderer>("MeshRenderer")
        .field("mesh", &MeshRenderer::mesh)
        .field("texture", &MeshRenderer::texture)
        .field("color", &MeshRenderer::color)
        .field("castShadows", &MeshRenderer::castShadows)
        .field("unlit", &MeshRenderer::unlit)
        .field("specular", &MeshRenderer::specular)
        .field("visible", &MeshRenderer::visible)
        .field("offset", &MeshRenderer::offset)
        .field("metallic", &MeshRenderer::metallic)
        .field("roughness", &MeshRenderer::roughness)
        .field("emissive", &MeshRenderer::emissive)
        .field("emissiveStrength", &MeshRenderer::emissiveStrength)
        .field("normalMap", &MeshRenderer::normalMap)
        .field("metallicRoughnessMap", &MeshRenderer::metallicRoughnessMap)
        .field("occlusionMap", &MeshRenderer::occlusionMap)
        .field("emissiveMap", &MeshRenderer::emissiveMap)
        .field("useModelMaterials", &MeshRenderer::useModelMaterials)
        .field("uvScale", &MeshRenderer::uvScale)
        .field("alphaCutoff", &MeshRenderer::alphaCutoff)
        .field("twoSided", &MeshRenderer::twoSided);
    registry.add<Camera3D>("Camera3D")
        .field("orthographic", &Camera3D::orthographic)
        .angle("fieldOfView", &Camera3D::fieldOfView)
        .field("viewHeight", &Camera3D::viewHeight)
        .field("nearPlane", &Camera3D::nearPlane)
        .field("farPlane", &Camera3D::farPlane)
        .field("clearColor", &Camera3D::clearColor);
    registry.add<DirectionalLight>("DirectionalLight")
        .field("color", &DirectionalLight::color)
        .field("intensity", &DirectionalLight::intensity)
        .field("shadows", &DirectionalLight::shadows)
        .field("shadowDistance", &DirectionalLight::shadowDistance);
    registry.add<PointLight>("PointLight")
        .field("color", &PointLight::color)
        .field("intensity", &PointLight::intensity)
        .field("range", &PointLight::range)
        .field("shadows", &PointLight::shadows);
    registry.add<SpotLight>("SpotLight")
        .field("color", &SpotLight::color)
        .field("intensity", &SpotLight::intensity)
        .field("range", &SpotLight::range)
        .field("innerAngle", &SpotLight::innerAngle)
        .field("outerAngle", &SpotLight::outerAngle)
        .field("shadows", &SpotLight::shadows);
    registry.add<Environment>("Environment")
        .field("ambient", &Environment::ambient)
        .field("fogColor", &Environment::fogColor)
        .field("fogDensity", &Environment::fogDensity)
        .field("sky", &Environment::sky)
        .field("skyImage", &Environment::skyImage)
        .field("skyZenith", &Environment::skyZenith)
        .field("skyHorizon", &Environment::skyHorizon)
        .field("skyGround", &Environment::skyGround)
        .field("skyIntensity", &Environment::skyIntensity)
        .field("skyRotation", &Environment::skyRotation)
        .field("showSky", &Environment::showSky)
        .field("sunSize", &Environment::sunSize)
        .field("sunIntensity", &Environment::sunIntensity)
        .field("wind", &Environment::wind);
    registry.add<PostProcess>("PostProcess")
        .field("exposure", &PostProcess::exposure)
        .field("tonemap", &PostProcess::tonemap)
        .field("bloom", &PostProcess::bloom)
        .field("bloomThreshold", &PostProcess::bloomThreshold)
        .field("ambientOcclusion", &PostProcess::ambientOcclusion)
        .field("aoRadius", &PostProcess::aoRadius)
        .field("antialiasing", &PostProcess::antialiasing)
        .field("msaa", &PostProcess::msaa);
    registerAnimationComponents(registry);
}

Mat4 viewMatrix(const Transform3D& transform) {
    return transpose(Mat4::rotation(transform.rotation)) * Mat4::translation(-transform.position);
}

Mat4 projectionMatrix(const Camera3D& camera, float aspect) {
    aspect = aspect > 0.0f ? aspect : 1.0f;
    if (camera.orthographic) {
        const float h = camera.viewHeight * 0.5f;
        const float w = h * aspect;
        return Mat4::orthographic(-w, w, -h, h, camera.nearPlane, camera.farPlane);
    }
    return Mat4::perspective(camera.fieldOfView, aspect, camera.nearPlane, camera.farPlane);
}

} // namespace splitter
