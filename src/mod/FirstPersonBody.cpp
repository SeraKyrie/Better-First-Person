#include "mod/FirstPersonBody.h"
#include "mod/SettingsMenu.h"

#include "ll/api/Config.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/mod/RegisterHelper.h"
#include "mc/client/model/models/Model.h"
#include "mc/client/model/models/DataDrivenGeometry.h"
#include "mc/client/game/ClientInstance.h"
#include "mc/client/game/IClientInstance.h"
#include "mc/client/options/IOptionRegistry.h"
#include "mc/client/model/geom/ModelPart.h"
#include "mc/client/renderer/actor/ActorRenderData.h"
#include "mc/client/renderer/actor/ActorRenderer.h"
#include "mc/client/renderer/actor/DataDrivenRenderer.h"
#include "mc/client/renderer/game/LevelRendererPlayer.h"
#include "mc/client/renderer/game/PlayerRenderingParameters.h"
#include "mc/client/renderer/BaseActorRenderContext.h"
#include "mc/client/renderer/controller/RenderController.h"
#include "mc/client/renderer/actor/v2/DataDrivenRendererV2.h"
#include "mc/client/renderer/game/ItemInHandRenderer.h"
#include "mc/deps/shared_types/v1_21_100/camera/PlayerViewMode.h"
#include "mc/deps/core/math/Vec3.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/renderer/Camera.h"
#include "mc/util/molang/ExpressionNode.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/ShapeType.h"
#include "mc/world/actor/RenderParams.h"
#include "mc/world/actor/animation/AnimationComponent.h"
#include "mc/world/actor/animation/BoneOrientation.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/phys/HitResult.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <glm/gtc/matrix_transform.hpp>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace first_person_body {

namespace {

using RenderPlayerModelFn = bool (*)(IClientInstance const*);

std::atomic<bool> firstPersonView{false};
std::atomic<bool> enabled{true};
std::atomic<bool> renderHookAttempted{false};
std::atomic<bool> cameraViewStackMissingLogged{false};
std::atomic<bool> localPlayerDitheringSuppressed{false};
std::atomic<LocalPlayer*> activeLocalPlayer{nullptr};
struct CameraOffset {
    float vertical;
    float forward;
    float left;
};

CameraOffset cameraOffsetStart{};
CameraOffset cameraOffsetTarget{};
std::chrono::steady_clock::time_point cameraOffsetTransitionStarted{};
bool cameraOffsetTransitionInitialized = false;
bool cameraLookUpInitialized = false;
bool cameraLookingUp = false;
bool cameraLookDownInitialized = false;
bool cameraLookingDown = false;
CameraMode lastDiagnosticCameraMode = CameraMode::Count;
CameraOffset lastDiagnosticRequestedOffset{};
std::chrono::steady_clock::time_point cameraDiagnosticChangedAt{};
bool cameraDiagnosticPending = false;
float cameraCollisionScale = 1.0F;
std::chrono::steady_clock::time_point cameraCollisionScaleUpdatedAt{};
bool cameraCollisionScaleInitialized = false;

char const* cameraModeName(CameraMode mode) {
    switch (mode) {
    case CameraMode::Normal:
        return "Normal";
    case CameraMode::LookingDown:
        return "Looking down";
    case CameraMode::LookingUp:
        return "Looking up";
    case CameraMode::Sneaking:
        return "Sneaking";
    case CameraMode::Swimming:
        return "Swimming";
    case CameraMode::Elytra:
        return "Elytra / gliding";
    case CameraMode::Bow:
        return "Drawing bow";
    case CameraMode::Crossbow:
        return "Crossbow";
    case CameraMode::Count:
        break;
    }
    return "Unknown";
}

CameraOffset interpolateCameraOffset(std::chrono::steady_clock::time_point now) {
    constexpr float transitionSeconds = 0.3f;
    constexpr float halfPi = 1.57079632679f;
    float elapsed = std::chrono::duration<float>(now - cameraOffsetTransitionStarted).count();
    float progress = std::clamp(elapsed / transitionSeconds, 0.0f, 1.0f);
    float easedProgress = std::sin(progress * halfPi);
    return {
        cameraOffsetStart.vertical + (cameraOffsetTarget.vertical - cameraOffsetStart.vertical) * easedProgress,
        cameraOffsetStart.forward + (cameraOffsetTarget.forward - cameraOffsetStart.forward) * easedProgress,
        cameraOffsetStart.left + (cameraOffsetTarget.left - cameraOffsetStart.left) * easedProgress
    };
}

CameraOffset smoothCameraOffset(CameraOffset requested, std::chrono::steady_clock::time_point now) {
    if (!cameraOffsetTransitionInitialized) {
        cameraOffsetStart = requested;
        cameraOffsetTarget = requested;
        cameraOffsetTransitionStarted = now;
        cameraOffsetTransitionInitialized = true;
        return requested;
    }

    CameraOffset current = interpolateCameraOffset(now);
    if (requested.vertical != cameraOffsetTarget.vertical || requested.forward != cameraOffsetTarget.forward
        || requested.left != cameraOffsetTarget.left) {
        cameraOffsetStart = current;
        cameraOffsetTarget = requested;
        cameraOffsetTransitionStarted = now;
    }
    return interpolateCameraOffset(now);
}

float smoothCameraCollisionScale(float requested, std::chrono::steady_clock::time_point now) {
    constexpr float smoothingSeconds = 0.08F;
    if (!cameraCollisionScaleInitialized) {
        cameraCollisionScale = requested;
        cameraCollisionScaleUpdatedAt = now;
        cameraCollisionScaleInitialized = true;
        return requested;
    }

    float elapsed = std::clamp(
        std::chrono::duration<float>(now - cameraCollisionScaleUpdatedAt).count(),
        0.0F,
        0.25F
    );
    float blend = 1.0F - std::exp(-elapsed / smoothingSeconds);
    cameraCollisionScale += (requested - cameraCollisionScale) * blend;
    cameraCollisionScaleUpdatedAt = now;
    return cameraCollisionScale;
}

void resetCameraOffsetState() {
    cameraOffsetTransitionInitialized = false;
    cameraLookUpInitialized = false;
    cameraLookingUp = false;
    cameraLookDownInitialized = false;
    cameraLookingDown = false;
    localPlayerDitheringSuppressed.store(false, std::memory_order_relaxed);
    lastDiagnosticCameraMode = CameraMode::Count;
    cameraDiagnosticPending = false;
    cameraCollisionScaleInitialized = false;
}

glm::vec3 clampCameraOffsetToBlocks(LocalPlayer& player, mce::Camera const& camera, glm::vec3 offset) {
    float offsetLength = glm::length(offset);
    if (offsetLength <= 0.001f) {
        return offset;
    }

    glm::vec3 cameraPosition = camera.mPosition.get();
    constexpr float clearance = 0.08f;
    Vec3 start{cameraPosition.x, cameraPosition.y, cameraPosition.z};
    Vec3 end{
        cameraPosition.x + offset.x,
        cameraPosition.y + offset.y,
        cameraPosition.z + offset.z
    };
    static std::function<bool(BlockSource const&, Block const&, bool)> const shouldCheckBlock =
        [](BlockSource const&, Block const&, bool) { return true; };
    HitResult hit = player.getDimensionBlockSource().clip(
        start,
        end,
        false,
        ShapeType::CollisionForCamera,
        static_cast<int>(std::ceil(offsetLength)),
        false,
        false,
        &player,
        shouldCheckBlock,
        false
    );
    if (hit.mType != HitResultType::Tile) {
        return offset;
    }

    glm::vec3 hitDelta{
        hit.mPos.x - cameraPosition.x,
        hit.mPos.y - cameraPosition.y,
        hit.mPos.z - cameraPosition.z
    };
    float safeDistance = std::max(0.0f, glm::length(hitDelta) - clearance);
    return offset * std::clamp(safeDistance / offsetLength, 0.0f, 1.0f);
}

ll::memory::FuncPtr renderPlayerModelTarget = nullptr;
RenderPlayerModelFn originalRenderPlayerModel = nullptr;

struct HiddenModelPartState {
    ModelPart* part;
    bool       wasVisible;
    bool       wasNeverRender;
};

struct HiddenVisibilityRuleState {
    ExpressionNode* expression;
    float           originalValue;
};

struct HiddenControllerVisibilityState {
    ExpressionNode* expression;
    std::variant<std::unique_ptr<ExpressionNode::IComplexExpression>, float> original;
};

struct ControllerVisibilityStateSet {
    std::vector<HiddenControllerVisibilityState> states;
};

struct HiddenBoneMatrixState {
    Matrix*    matrix;
    glm::mat4  original;
    glm::mat4  replacement;
};

std::vector<HiddenModelPartState> hiddenV2Parts;
std::unordered_set<ModelPart*> hiddenV2PartSet;
std::shared_ptr<ActorRenderer> hiddenV2Renderer;
std::vector<HiddenBoneMatrixState> hiddenV2BoneMatrices;
std::unordered_set<Matrix*> hiddenV2BoneMatrixSet;
ControllerVisibilityStateSet hiddenV2ControllerVisibility;

bool isHeadVisibilityPart(std::string const& name) {
    return name.find("head") != std::string::npos || name.find("hat") != std::string::npos
        || name.find("helmet") != std::string::npos;
}

void overrideControllerVisibility(
    ExpressionNode& expression,
    ControllerVisibilityStateSet& stateSet,
    float value
) {
    for (auto const& state : stateSet.states) {
        if (state.expression == &expression) {
            return;
        }
    }
    auto& expressionImpl = expression.mImpl.get();
    auto& state = stateSet.states.emplace_back();
    state.expression = &expression;
    state.original = std::move(expressionImpl);
    expressionImpl = value;
}

void suppressControllerVisibility(ExpressionNode& expression, ControllerVisibilityStateSet& stateSet) {
    overrideControllerVisibility(expression, stateSet, 0.0F);
}

void suppressModelControllerVisibility(Model* model, ControllerVisibilityStateSet& stateSet) {
    if (model == nullptr) {
        return;
    }
    for (auto const& [controller, _] : model->mRenderControllers.get()) {
        if (controller == nullptr) {
            continue;
        }
        for (auto& [partName, expression] : controller->mPartVisibility.get()) {
            if (isHeadVisibilityPart(partName)) {
                suppressControllerVisibility(expression, stateSet);
            }
        }
    }
}

void restoreControllerVisibility(ControllerVisibilityStateSet& stateSet) {
    while (!stateSet.states.empty()) {
        auto& state = stateSet.states.back();
        state.expression->mImpl.get() = std::move(state.original);
        stateSet.states.pop_back();
    }
}

std::vector<ModelPart*> const& headModelParts(Model* model) {
    struct Cache {
        Model*      model = nullptr;
        void const* allPartsData = nullptr;
        void const* geometriesData = nullptr;
        size_t      partCount = 0;
        std::vector<ModelPart*> parts;
    };
    thread_local Cache cache;
    if (model == nullptr) {
        cache.model = nullptr;
        cache.parts.clear();
        return cache.parts;
    }

    auto const& allParts = model->mAllParts.get();
    auto const& geometries = model->mGeometries.get();
    size_t partCount = allParts.size();
    for (auto const& geometry : geometries) {
        if (geometry != nullptr) {
            partCount += geometry->mModelParts.get().size();
        }
    }
    if (cache.model == model && cache.allPartsData == allParts.data()
        && cache.geometriesData == geometries.data() && cache.partCount == partCount) {
        return cache.parts;
    }

    cache.parts.clear();
    std::vector<ModelPart*> pending;
    std::unordered_set<ModelPart*> visited;
    pending.reserve(partCount);
    cache.parts.reserve(partCount);
    visited.reserve(partCount);
    auto addHeadRoot = [&](ModelPart* part) {
        if (part != nullptr && isHeadVisibilityPart(part->mName.get().getString())) {
            pending.push_back(part);
        }
    };

    for (ModelPart* part : allParts) {
        addHeadRoot(part);
    }
    for (auto const& geometry : geometries) {
        if (geometry == nullptr) {
            continue;
        }
        for (ModelPart& part : geometry->mModelParts.get()) {
            addHeadRoot(&part);
        }
    }

    while (!pending.empty()) {
        ModelPart* part = pending.back();
        pending.pop_back();
        if (!visited.insert(part).second) {
            continue;
        }
        cache.parts.push_back(part);
        for (ModelPart* child : part->mChildren.get()) {
            if (child != nullptr) {
                pending.push_back(child);
            }
        }
    }
    cache.model = model;
    cache.allPartsData = allParts.data();
    cache.geometriesData = geometries.data();
    cache.partCount = partCount;
    return cache.parts;
}

template <typename Callback>
void forEachHeadModelPart(Model* model, Callback&& callback) {
    for (ModelPart* part : headModelParts(model)) {
        callback(part);
    }
}

void restoreHiddenV2HeadBones() {
    for (auto const& state : hiddenV2BoneMatrices) {
        auto& current = state.matrix->_m.get();
        if (current == state.replacement) {
            current = state.original;
        }
    }
    hiddenV2BoneMatrices.clear();
    hiddenV2BoneMatrixSet.clear();
}

void suppressAnimationHeadBones(AnimationComponent* component) {
    if (component == nullptr) {
        return;
    }
    for (auto& [_, bones] : component->mBoneOrientations.get()) {
        for (BoneOrientation& bone : bones) {
            HashedString const& boneName = bone.mName;
            bool headBone = isHeadVisibilityPart(boneName.getString());
            if (!headBone) {
                continue;
            }
            Matrix& matrix = bone.mMatrix;
            auto& current = matrix._m.get();
            if (!hiddenV2BoneMatrixSet.insert(&matrix).second) {
                continue;
            }
            glm::mat4 replacement = glm::scale(current, glm::vec3(0.00001f));
            hiddenV2BoneMatrices.push_back({&matrix, current, replacement});
            current = replacement;
        }
    }
}

void restoreHiddenV2Parts() {
    for (auto const& state : hiddenV2Parts) {
        state.part->mVisible = state.wasVisible;
        state.part->mNeverRender = state.wasNeverRender;
    }
    hiddenV2Parts.clear();
    hiddenV2PartSet.clear();
    hiddenV2Renderer.reset();
    restoreControllerVisibility(hiddenV2ControllerVisibility);
    restoreHiddenV2HeadBones();
}

bool restoreV2HeadForUi() {
    if (hiddenV2Renderer == nullptr
        || (hiddenV2Parts.empty() && hiddenV2ControllerVisibility.states.empty() && hiddenV2BoneMatrices.empty())) {
        return false;
    }

    for (auto const& state : hiddenV2Parts) {
        state.part->mVisible = state.wasVisible;
        state.part->mNeverRender = state.wasNeverRender;
    }
    restoreControllerVisibility(hiddenV2ControllerVisibility);
    restoreHiddenV2HeadBones();
    return true;
}

void reapplyV2HeadAfterUi(LocalPlayer* player) {
    for (auto const& state : hiddenV2Parts) {
        state.part->mVisible = false;
        state.part->mNeverRender = true;
    }
    if (hiddenV2Renderer != nullptr) {
        suppressModelControllerVisibility(hiddenV2Renderer->mModel.get(), hiddenV2ControllerVisibility);
    }
    if (player != nullptr) {
        suppressAnimationHeadBones(player->mAnimationComponent.get());
        suppressAnimationHeadBones(player->mFirstPersonAnimationComponent.get());
    }
}

void suppressV2ModelHead(std::shared_ptr<ActorRenderer> const& renderer) {
    if (renderer == nullptr) {
        return;
    }
    if (hiddenV2Renderer != nullptr && hiddenV2Renderer.get() != renderer.get()) {
        restoreHiddenV2Parts();
    }
    auto* model = renderer->mModel.get();
    if (model == nullptr) {
        return;
    }
    hiddenV2Renderer = renderer;
    suppressModelControllerVisibility(model, hiddenV2ControllerVisibility);
    auto const& parts = headModelParts(model);
    hiddenV2Parts.reserve(parts.size());
    hiddenV2PartSet.reserve(parts.size());
    for (ModelPart* part : parts) {
        if (hiddenV2PartSet.insert(part).second) {
            hiddenV2Parts.push_back({part, part->mVisible, part->mNeverRender});
        }
        part->mVisible = false;
        part->mNeverRender = true;
    }
}

void suppressHeadInFirstPersonPartVisibility(
    ModelPart*                               part,
    std::vector<HiddenVisibilityRuleState>& hiddenRules
) {
    if (part == nullptr) {
        return;
    }

    for (auto [controller, expression] : part->mIsVisibleMap.get()) {
        if (controller == nullptr) {
            continue;
        }
        auto* constantValue = std::get_if<float>(&expression.mImpl.get());
        if (constantValue != nullptr && *constantValue != 0.0f) {
            hiddenRules.push_back({&expression, *constantValue});
            *constantValue = 0.0f;
        }
    }
}

bool renderPlayerModelDetour(IClientInstance const* client) {
    auto* player = client->getLocalPlayer();
    bool isFirstPerson = firstPersonView.load(std::memory_order_relaxed);
    if (enabled.load(std::memory_order_relaxed) && isFirstPerson && player != nullptr) {
        return true;
    }
    return originalRenderPlayerModel(client);
}

LL_TYPE_INSTANCE_HOOK(
    HideFirstPersonHeadHook,
    ll::memory::HookPriority::Low,
    DataDrivenRenderer,
    &DataDrivenRenderer::$render,
    void,
    BaseActorRenderContext& renderContext,
    ActorRenderData& actorRenderData
) {
    struct HiddenPartState {
        ModelPart* part;
        bool       wasVisible;
        bool       wasNeverRender;
    };
    std::vector<HiddenPartState> hiddenParts;
    std::vector<HiddenVisibilityRuleState> hiddenVisibilityRules;
    ControllerVisibilityStateSet hiddenControllerVisibility;
    struct RestoreControllerVisibility {
        ControllerVisibilityStateSet& stateSet;
        ~RestoreControllerVisibility() { restoreControllerVisibility(stateSet); }
    } restoreControllerVisibilityOnExit{hiddenControllerVisibility};
    auto* player = activeLocalPlayer.load(std::memory_order_relaxed);
    if (actorRenderData.mIsInUI) {
        bool restoredV2Head = restoreV2HeadForUi();
        origin(renderContext, actorRenderData);
        if (restoredV2Head) {
            if (enabled.load(std::memory_order_relaxed) && firstPersonView.load(std::memory_order_relaxed)
                && player != nullptr) {
                reapplyV2HeadAfterUi(player);
            } else {
                restoreHiddenV2Parts();
            }
        }
        return;
    }
    if (enabled.load(std::memory_order_relaxed) && firstPersonView.load(std::memory_order_relaxed)
        && player != nullptr && actorRenderData.mActor == player) {
        auto* model = mModel.get();
        suppressModelControllerVisibility(model, hiddenControllerVisibility);
        auto const& headParts = headModelParts(model);
        hiddenParts.reserve(headParts.size());
        hiddenVisibilityRules.reserve(headParts.size());
        auto hidePart = [&](ModelPart* part) {
            hiddenParts.push_back({part, part->mVisible, part->mNeverRender});
            part->mVisible = false;
            part->mNeverRender = true;
            suppressHeadInFirstPersonPartVisibility(part, hiddenVisibilityRules);
        };
        if (model != nullptr) {
            forEachHeadModelPart(model, hidePart);
        }
    }
    origin(renderContext, actorRenderData);
    for (auto const& state : hiddenParts) {
        state.part->mVisible = state.wasVisible;
        state.part->mNeverRender = state.wasNeverRender;
    }
    for (auto const& state : hiddenVisibilityRules) {
        std::get<float>(state.expression->mImpl.get()) = state.originalValue;
    }
}

LL_TYPE_INSTANCE_HOOK(
    DataDrivenRendererV2ActorSubmitHook,
    ll::memory::HookPriority::Low,
    DataDrivenRendererV2,
    &DataDrivenRendererV2::tryAddActor,
    bool,
    Actor& actor,
    std::shared_ptr<ActorRenderer> const& renderer,
    ShadowContext shadowContext
) {
    auto* player = activeLocalPlayer.load(std::memory_order_relaxed);
    if (actor.mIsRenderingInUI) {
        bool restoredV2Head = restoreV2HeadForUi();
        bool result = origin(actor, renderer, shadowContext);
        if (restoredV2Head) {
            reapplyV2HeadAfterUi(player);
        }
        return result;
    }
    bool suppressHead = enabled.load(std::memory_order_relaxed)
        && firstPersonView.load(std::memory_order_relaxed)
        && player != nullptr && &actor == player;
    if (suppressHead) {
        auto* localPlayer = static_cast<Player*>(player);
        suppressAnimationHeadBones(actor.mAnimationComponent.get());
        suppressAnimationHeadBones(localPlayer->mFirstPersonAnimationComponent.get());
        suppressV2ModelHead(renderer);
    }
    bool result = origin(actor, renderer, shadowContext);
    if (suppressHead && !result) {
        restoreHiddenV2Parts();
    }
    return result;
}

LL_TYPE_INSTANCE_HOOK(
    DataDrivenRendererV2FrameHook,
    ll::memory::HookPriority::Low,
    DataDrivenRendererV2,
    &DataDrivenRendererV2::generateFrame,
    uint,
    GameplayRelatedRenderData const& renderData
) {
    uint result = origin(renderData);
    restoreHiddenV2Parts();
    restoreHiddenV2HeadBones();
    return result;
}

bool installRenderPlayerModelHook(IClientInstance& client) {
    if (renderHookAttempted.exchange(true, std::memory_order_relaxed)) {
        return renderPlayerModelTarget != nullptr;
    }

    auto vtableIndex = ll::memory::getVtableIndex(&IClientInstance::getRenderPlayerModel);
    if (!vtableIndex) {
        FirstPersonBodyMod::getInstance().getSelf().getLogger().error(
            "Could not resolve the local player model vtable slot."
        );
        return false;
    }

    auto** vtable = *reinterpret_cast<void***>(&client);
    renderPlayerModelTarget = vtable[*vtableIndex];
    if (renderPlayerModelTarget == nullptr) {
        FirstPersonBodyMod::getInstance().getSelf().getLogger().error(
            "The local player model vtable entry is null."
        );
        return false;
    }

    auto result = ll::memory::hook(
        renderPlayerModelTarget,
        ll::memory::toFuncPtr(&renderPlayerModelDetour),
        reinterpret_cast<ll::memory::FuncPtr*>(&originalRenderPlayerModel),
        ll::memory::HookPriority::Low
    );
    if (result != 0) {
        renderPlayerModelTarget = nullptr;
        FirstPersonBodyMod::getInstance().getSelf().getLogger().error(
            "Failed to hook the local player model visibility query."
        );
        return false;
    }

    return true;
}

bool removeRenderPlayerModelHook() {
    if (renderPlayerModelTarget == nullptr) {
        renderHookAttempted.store(false, std::memory_order_relaxed);
        return true;
    }
    if (!ll::memory::unhook(
            renderPlayerModelTarget,
            ll::memory::toFuncPtr(&renderPlayerModelDetour)
        )) {
        return false;
    }
    renderPlayerModelTarget = nullptr;
    originalRenderPlayerModel = nullptr;
    renderHookAttempted.store(false, std::memory_order_relaxed);
    return true;
}

LL_TYPE_INSTANCE_HOOK(
    VanillaFirstPersonItemsHook,
    ll::memory::HookPriority::Low,
    ItemInHandRenderer,
    &ItemInHandRenderer::renderFirstPerson,
    void,
    BaseActorRenderContext& renderContext,
    Matrix const& previous,
    ItemContextFlags flags
) {
    auto* player = activeLocalPlayer.load(std::memory_order_relaxed);
    if (enabled.load(std::memory_order_relaxed) && firstPersonView.load(std::memory_order_relaxed)
        && player != nullptr) {
        return;
    }
    origin(renderContext, previous, flags);
}

LL_TYPE_INSTANCE_HOOK(
    FirstPersonDitheringHook,
    ll::memory::HookPriority::Low,
    RenderParams,
    &RenderParams::init,
    RenderParams&,
    BaseActorRenderContext* renderContext,
    Actor* actor,
    AnimationComponent* animationComponent,
    MolangVariableMap* variableMap,
    std::shared_ptr<DataDrivenModel> model,
    float frameAlpha,
    float modelScale,
    bool isDitheringEnabled
) {
    auto* player = activeLocalPlayer.load(std::memory_order_relaxed);
    bool suppressDithering = enabled.load(std::memory_order_relaxed)
        && firstPersonView.load(std::memory_order_relaxed)
        && localPlayerDitheringSuppressed.load(std::memory_order_relaxed)
        && player != nullptr && actor == player && !actor->mIsRenderingInUI;
    return origin(
        renderContext,
        actor,
        animationComponent,
        variableMap,
        std::move(model),
        frameAlpha,
        modelScale,
        suppressDithering ? false : isDitheringEnabled
    );
}

LL_TYPE_INSTANCE_HOOK(
    FirstPersonViewHook,
    ll::memory::HookPriority::High,
    LevelRendererPlayer,
    &LevelRendererPlayer::setupCamera,
    void,
    mce::Camera& camera,
    float alpha
) {
    origin(camera, alpha);
    auto* player = mClientInstance.getLocalPlayer();
    auto perspective = mClientInstance.getOptions().getPlayerViewPerspective();
    bool isFirstPerson =
        perspective == static_cast<int>(SharedTypes::v1_21_100::PlayerViewMode::FirstPerson);
    if (isFirstPerson && player != nullptr) {
        glm::vec3 viewDirection = camera.mForward.get();
        float viewY = viewDirection.y;
        float viewLength = glm::length(viewDirection);
        if (viewLength > 0.001f) {
            viewDirection /= viewLength;
        }
        bool isSneaking = player->isSneaking();
        CameraMode cameraMode = CameraMode::Normal;
        if (player->isSwimming()) {
            cameraLookUpInitialized = false;
            cameraLookingUp = false;
            cameraLookDownInitialized = false;
            cameraLookingDown = false;
            localPlayerDitheringSuppressed.store(false, std::memory_order_relaxed);
            cameraMode = player->isSprinting() ? CameraMode::Swimming : CameraMode::Normal;
        } else if (player->isGliding()) {
            cameraLookUpInitialized = false;
            cameraLookingUp = false;
            cameraLookDownInitialized = false;
            cameraLookingDown = false;
            localPlayerDitheringSuppressed.store(false, std::memory_order_relaxed);
            cameraMode = CameraMode::Elytra;
        } else {
            constexpr float lookDownEnterThreshold = -0.34F;
            constexpr float lookDownExitThreshold = -0.18F;
            if (!cameraLookDownInitialized) {
                cameraLookingDown = viewY <= lookDownEnterThreshold;
                cameraLookDownInitialized = true;
            } else if (cameraLookingDown) {
                if (viewY > lookDownExitThreshold) {
                    cameraLookingDown = false;
                }
            } else if (viewY < lookDownEnterThreshold) {
                cameraLookingDown = true;
            }
            localPlayerDitheringSuppressed.store(cameraLookingDown, std::memory_order_relaxed);

            float lookUpThreshold = isSneaking ? 0.5f : 0.7f;
            if (!cameraLookUpInitialized) {
                cameraLookingUp = viewY >= lookUpThreshold;
                cameraLookUpInitialized = true;
            } else if (cameraLookingUp) {
                if (viewY < lookUpThreshold - 0.04f) {
                    cameraLookingUp = false;
                }
            } else {
                if (viewY > lookUpThreshold + 0.04f) {
                    cameraLookingUp = true;
                }
            }
            auto const& heldItem = player->getSelectedItem();
            std::string itemName = heldItem.getRawNameId();
            bool isBow = itemName == "bow" || itemName == "minecraft:bow";
            bool isCrossbow = itemName == "crossbow" || itemName == "minecraft:crossbow";
            if (isBow && player->getItemUseDuration() > 0) {
                cameraMode = CameraMode::Bow;
            } else if (isCrossbow) {
                cameraMode = CameraMode::Crossbow;
            } else if (isSneaking && !player->isFlying()) {
                cameraMode = CameraMode::Sneaking;
            } else if (cameraLookingDown) {
                cameraMode = CameraMode::LookingDown;
            } else if (cameraLookingUp) {
                cameraMode = CameraMode::LookingUp;
            }
        }
        auto settings = FirstPersonBodyMod::getInstance().getSettings();
        CameraPosition const& selectedPosition = settings.cameraPositions[static_cast<std::size_t>(cameraMode)];
        CameraOffset requestedOffset{selectedPosition.vertical, selectedPosition.forward, selectedPosition.left};
        auto const now = std::chrono::steady_clock::now();
        CameraOffset offset = smoothCameraOffset(requestedOffset, now);
        glm::vec3 forwardOffset{0.0f};
        if (std::abs(offset.forward) > 0.001f && viewLength > 0.001f) {
            glm::vec3 horizontalForward = viewDirection;
            horizontalForward.y = 0.0f;
            float horizontalForwardLength = glm::length(horizontalForward);
            if (horizontalForwardLength > 0.001f) {
                forwardOffset = horizontalForward * (offset.forward / horizontalForwardLength);
            }
            if (player->isGliding() || player->isSwimming()) {
                forwardOffset.y = 0.0f;
            } else {
                forwardOffset.y = std::clamp(viewDirection.y * offset.forward, -0.1f, 0.1f);
            }
        }
        glm::vec3 right = camera.mRight.get();
        right.y = 0.0f;
        float rightLength = std::sqrt(right.x * right.x + right.z * right.z);
        glm::vec3 leftOffset{0.0f};
        if (std::abs(offset.left) > 0.001f && rightLength > 0.001f) {
            leftOffset = right * (-offset.left / rightLength);
        }
        glm::vec3 worldOffset{
            forwardOffset.x + leftOffset.x,
            forwardOffset.y + offset.vertical + leftOffset.y,
            forwardOffset.z + leftOffset.z
        };
        glm::vec3 const requestedWorldOffset = worldOffset;
        float const requestedWorldOffsetLength = glm::length(requestedWorldOffset);
        glm::vec3 const clampedWorldOffset = settings.cameraCollision
            ? clampCameraOffsetToBlocks(*player, camera, requestedWorldOffset)
            : requestedWorldOffset;
        if (requestedWorldOffsetLength > 0.001F) {
            float const collisionScale = std::clamp(
                glm::length(clampedWorldOffset) / requestedWorldOffsetLength,
                0.0F,
                1.0F
            );
            worldOffset = requestedWorldOffset * smoothCameraCollisionScale(collisionScale, now);
        } else {
            worldOffset = clampedWorldOffset;
        }
        bool const diagnosticChanged =
            cameraMode != lastDiagnosticCameraMode
            || requestedOffset.vertical != lastDiagnosticRequestedOffset.vertical
            || requestedOffset.forward != lastDiagnosticRequestedOffset.forward
            || requestedOffset.left != lastDiagnosticRequestedOffset.left;
        if (diagnosticChanged) {
            lastDiagnosticCameraMode = cameraMode;
            lastDiagnosticRequestedOffset = requestedOffset;
            cameraDiagnosticChangedAt = now;
            cameraDiagnosticPending = true;
        }
        if (cameraDiagnosticPending
            && std::chrono::duration<float>(now - cameraDiagnosticChangedAt).count() >= 0.6F) {
            FirstPersonBodyMod::getInstance().getSelf().getLogger().info(
                "{} camera profile active: viewY={}, requested=({}, {}, {}), applied=({}, {}, {}).",
                cameraModeName(cameraMode),
                viewY,
                requestedOffset.vertical,
                requestedOffset.forward,
                requestedOffset.left,
                worldOffset.x,
                worldOffset.y,
                worldOffset.z
            );
            cameraDiagnosticPending = false;
        }
        if (camera.viewMatrixStack->stack->empty()) {
            if (!cameraViewStackMissingLogged.exchange(true, std::memory_order_relaxed)) {
                FirstPersonBodyMod::getInstance().getSelf().getLogger().error(
                    "Could not apply the first-person camera offset: view matrix stack is empty."
                );
            }
        } else {
            glm::vec3 cameraPosition = camera.mPosition.get();
            auto& viewMatrix = *camera.viewMatrixStack->getTop()._m;
            glm::vec3 cameraSpaceOffset = glm::vec3(viewMatrix * glm::vec4{-worldOffset, 0.0f});
            viewMatrix[3] += glm::vec4{cameraSpaceOffset, 0.0f};
            camera.updateViewMatrixDependencies();
            camera.mPosition = cameraPosition + worldOffset;
            (*mRenderingParameters).mView = viewMatrix;
        }
    } else {
        resetCameraOffsetState();
    }
    auto* previousPlayer = activeLocalPlayer.load(std::memory_order_relaxed);
    if (!isFirstPerson || previousPlayer != player) {
        restoreHiddenV2Parts();
    }
    activeLocalPlayer.store(player, std::memory_order_relaxed);
    firstPersonView.store(isFirstPerson, std::memory_order_relaxed);
    if (!renderHookAttempted.load(std::memory_order_relaxed)) {
        installRenderPlayerModelHook(mClientInstance);
    }
}

} // namespace

FirstPersonBodyMod& FirstPersonBodyMod::getInstance() {
    static FirstPersonBodyMod instance;
    return instance;
}

bool FirstPersonBodyMod::load() {
    auto configPath = getSelf().getConfigDir() / "config.json";
    auto legacyConfigPath = ll::mod::getModsRoot() / "FirstPersonBody" / "config" / "config.json";
    bool const migrateLegacyConfig = !std::filesystem::exists(configPath)
        && legacyConfigPath != configPath
        && std::filesystem::exists(legacyConfigPath);
    auto const& sourceConfigPath = migrateLegacyConfig ? legacyConfigPath : configPath;
    auto migrateConfig = [](FirstPersonBodyConfig& config, nlohmann::ordered_json& data) {
        int const version = data.value("version", 0);
        auto positions = data.find("cameraPositions");
        if (positions != data.end() && positions->is_array()
            && ((version == 2 && positions->size() == 10) || (version == 3 && positions->size() == 9))) {
            auto const oldPositions = *positions;
            if (version == 2) {
                data["cameraPositions"] = nlohmann::ordered_json::array({
                    oldPositions[0],
                    oldPositions[1],
                    oldPositions[2],
                    oldPositions[3],
                    oldPositions[6],
                    oldPositions[7],
                    oldPositions[8],
                    oldPositions[9]
                });
            } else {
                data["cameraPositions"] = nlohmann::ordered_json::array({
                    oldPositions[0],
                    oldPositions[1],
                    oldPositions[2],
                    oldPositions[3],
                    oldPositions[5],
                    oldPositions[6],
                    oldPositions[7],
                    oldPositions[8]
                });
            }
        }
        return ll::config::defaultConfigUpdater(config, data);
    };
    bool needsSave = !ll::config::loadConfig(mConfig, sourceConfigPath, migrateConfig);
    needsSave = needsSave || migrateLegacyConfig;

    needsSave = needsSave || mConfig.version != 5;
    mConfig.version = 5;
    if (mConfig.menuKey < 1 || mConfig.menuKey > 0xff) {
        mConfig.menuKey = 0x76;
        needsSave = true;
    }
    for (auto& position : mConfig.cameraPositions) {
        auto normalize = [&needsSave](float& value) {
            float normalized = std::clamp(std::isfinite(value) ? value : 0.0F, -3.0F, 3.0F);
            if (normalized != value) {
                needsSave = true;
                value = normalized;
            }
        };
        normalize(position.vertical);
        normalize(position.forward);
        normalize(position.left);
    }
    if (needsSave && !ll::config::saveConfig(mConfig, configPath)) {
        getSelf().getLogger().error("Failed to save Better First Person configuration.");
        return false;
    }
    mEnabled = mConfig.enabled;
    enabled.store(mEnabled, std::memory_order_relaxed);
    return true;
}

FirstPersonBodyConfig FirstPersonBodyMod::getSettings() const {
    std::lock_guard lock(mConfigMutex);
    return mConfig;
}

void FirstPersonBodyMod::updateSettings(FirstPersonBodyConfig settings, bool persist) {
    settings.version = 5;
    if (settings.menuKey < 1 || settings.menuKey > 0xff) {
        settings.menuKey = 0x76;
    }
    for (auto& position : settings.cameraPositions) {
        position.vertical = std::clamp(std::isfinite(position.vertical) ? position.vertical : 0.0F, -3.0F, 3.0F);
        position.forward = std::clamp(std::isfinite(position.forward) ? position.forward : 0.0F, -3.0F, 3.0F);
        position.left = std::clamp(std::isfinite(position.left) ? position.left : 0.0F, -3.0F, 3.0F);
    }
    {
        std::lock_guard lock(mConfigMutex);
        mConfig = settings;
    }
    mEnabled = settings.enabled;
    enabled.store(mEnabled, std::memory_order_relaxed);
    if (persist && !ll::config::saveConfig(settings, getSelf().getConfigDir() / "config.json")) {
        getSelf().getLogger().error("Failed to persist Better First Person settings.");
    }
}

bool FirstPersonBodyMod::enable() {
    if (!mEnabled) {
        return true;
    }
    if (FirstPersonViewHook::hook() != 0) {
        getSelf().getLogger().error("Failed to install the first-person view hook.");
        return false;
    }
    if (VanillaFirstPersonItemsHook::hook() != 0) {
        getSelf().getLogger().error("Failed to install the vanilla first-person item suppression hook.");
        if (!FirstPersonViewHook::unhook()) {
            getSelf().getLogger().error("Failed to roll back the first-person view hook.");
        }
        return false;
    }
    if (FirstPersonDitheringHook::hook() != 0) {
        getSelf().getLogger().error("Failed to install the local-player dithering hook.");
        if (!VanillaFirstPersonItemsHook::unhook()) {
            getSelf().getLogger().error("Failed to roll back the first-person item hook.");
        }
        if (!FirstPersonViewHook::unhook()) {
            getSelf().getLogger().error("Failed to roll back the first-person view hook.");
        }
        return false;
    }
    if (HideFirstPersonHeadHook::hook() != 0) {
        getSelf().getLogger().error("Failed to install the legacy first-person head suppression hook.");
        if (!FirstPersonDitheringHook::unhook()) {
            getSelf().getLogger().error("Failed to roll back the dithering hook.");
        }
        if (!VanillaFirstPersonItemsHook::unhook()) {
            getSelf().getLogger().error("Failed to roll back the first-person item hook.");
        }
        if (!FirstPersonViewHook::unhook()) {
            getSelf().getLogger().error("Failed to roll back the first-person view hook.");
        }
        return false;
    }
    if (DataDrivenRendererV2ActorSubmitHook::hook() != 0) {
        getSelf().getLogger().error("Failed to install the V2 first-person head suppression hook.");
        if (!HideFirstPersonHeadHook::unhook()) {
            getSelf().getLogger().error("Failed to roll back the legacy head suppression hook.");
        }
        if (!FirstPersonDitheringHook::unhook()) {
            getSelf().getLogger().error("Failed to roll back the dithering hook.");
        }
        if (!VanillaFirstPersonItemsHook::unhook()) {
            getSelf().getLogger().error("Failed to roll back the first-person item hook.");
        }
        if (!FirstPersonViewHook::unhook()) {
            getSelf().getLogger().error("Failed to roll back the first-person view hook.");
        }
        return false;
    }
    if (DataDrivenRendererV2FrameHook::hook() != 0) {
        getSelf().getLogger().error("Failed to install the V2 head restoration hook.");
        if (!DataDrivenRendererV2ActorSubmitHook::unhook()) {
            getSelf().getLogger().error("Failed to roll back the V2 head suppression hook.");
        }
        if (!HideFirstPersonHeadHook::unhook()) {
            getSelf().getLogger().error("Failed to roll back the legacy head suppression hook.");
        }
        if (!FirstPersonDitheringHook::unhook()) {
            getSelf().getLogger().error("Failed to roll back the dithering hook.");
        }
        if (!VanillaFirstPersonItemsHook::unhook()) {
            getSelf().getLogger().error("Failed to roll back the first-person item hook.");
        }
        if (!FirstPersonViewHook::unhook()) {
            getSelf().getLogger().error("Failed to roll back the first-person view hook.");
        }
        return false;
    }
    mHookInstalled = true;
    if (!settings_menu::start()) {
        getSelf().getLogger().error("Failed to start the mouse-driven camera settings menu.");
    }
    return true;
}

bool FirstPersonBodyMod::disable() {
    settings_menu::stop();
    if (mHookInstalled) {
        bool cameraHookRemoved = FirstPersonViewHook::unhook();
        bool itemHookRemoved = VanillaFirstPersonItemsHook::unhook();
        bool ditheringHookRemoved = FirstPersonDitheringHook::unhook();
        bool legacyHeadHookRemoved = HideFirstPersonHeadHook::unhook();
        bool v2HeadHookRemoved = DataDrivenRendererV2ActorSubmitHook::unhook();
        bool v2FrameHookRemoved = DataDrivenRendererV2FrameHook::unhook();
        if (!cameraHookRemoved || !itemHookRemoved || !ditheringHookRemoved || !legacyHeadHookRemoved
            || !v2HeadHookRemoved || !v2FrameHookRemoved) {
            getSelf().getLogger().error("Failed to remove one or more Better First Person hooks.");
            return false;
        }
        restoreHiddenV2Parts();
    }
    mHookInstalled = false;
    firstPersonView.store(false, std::memory_order_relaxed);
    if (!removeRenderPlayerModelHook()) {
        getSelf().getLogger().error("Failed to remove the local player model visibility hook.");
        return false;
    }
    return true;
}

} // namespace first_person_body

LL_REGISTER_MOD(first_person_body::FirstPersonBodyMod, first_person_body::FirstPersonBodyMod::getInstance());
