

#include "Headers/PointLightSystem.h"

#include "Core/Headers/PlatformContext.h"
#include "ECS/Components/Headers/PointLightComponent.h"
#include "Platform/Video/Headers/GFXDevice.h"

namespace Divide {
    PointLightSystem::PointLightSystem(ECS::ECSEngine& parentEngine, PlatformContext& context)
        : PlatformContextComponent(context),
          ECSSystem(parentEngine)
    {
    }

    void PointLightSystem::PreUpdate(const F32 dt) {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        Parent::PreUpdate(dt);
        for (PointLightComponent* comp : _componentCache) {
            if (comp->_drawImpostor) {
                IM::SphereDescriptor descriptor;
                descriptor.center = comp->positionCache();

                descriptor.colour = Util::ToByteColour(comp->getDiffuseColour());
                if (comp->rectangle().active())
                {
                    const float2 halfSize = comp->rectangle()._size * 0.5f;
                    const float3 right = comp->emitterRight();
                    const float3 normal = comp->emitterNormal();
                    IM::OBBDescriptor panel;
                    panel.colour = descriptor.colour;
                    panel.box = OBB(descriptor.center, float3(halfSize.x, halfSize.y, 0.f), { right, Cross(right, normal), -normal });
                    context().gfx().debugDrawOBB(comp->getGUID(), panel);

                    IM::ConeDescriptor facing;
                    facing.root = descriptor.center;
                    facing.direction = normal;
                    facing.length = std::min(halfSize.x, halfSize.y);
                    facing.radius = 0.15f * facing.length;
                    facing.colour = descriptor.colour;
                    context().gfx().debugDrawCone(comp->getGUID(), facing);
                }
                else
                {
                    descriptor.radius = 0.5f;
                    context().gfx().debugDrawSphere(comp->getGUID(), descriptor);
                }

                descriptor.radius = comp->range();
                descriptor.colour = DefaultColours::GREEN_U8;
                context().gfx().debugDrawSphere(comp->getGUID() + 1, descriptor);
            }
        }
    }

} //namespace Divide
