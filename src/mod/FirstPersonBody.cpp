#include "mod/FirstPersonBody.h"
#include "mod/SettingsMenu.h"

#include "ll/api/Config.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/memory/Memory.h"
#include "ll/api/mod/RegisterHelper.h"
#include "mc/client/model/models/Model.h"
#include "mc/client/model/models/DataDrivenGeometry.h"
#include "mc/client/game/ClientInstance.h"
#include "mc/client/game/IClientInstance.h"
#include "mc/client/hitresult/HitDetectSystem.h"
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
#include "mc/deps/ecs/gamerefs_entity/EntityContext.h"
#include "mc/entity/components/VanillaOffsetComponent.h"
#include "mc/deps/shared_types/v1_21_100/camera/PlayerViewMode.h"
#include "mc/deps/core/math/Vec3.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/renderer/Camera.h"
#include "mc/util/molang/ExpressionNode.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/ShapeType.h"
#include "mc/world/gamemode/GameMode.h"
#include "mc/world/gamemode/SurvivalMode.h"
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
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <glm/gtc/matrix_transform.hpp>
#include <memory>
#include <nlohmann/json.hpp>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace first_person_body {

namespace {

using RenderPlayerModelFn = bool (*)(IClientInstance const*);

struct CameraPickTarget {
    BlockPos block;
    uchar face;
};

std::atomic<bool> firstPersonView{false};
std::atomic<bool> enabled{true};
std::atomic<bool> renderHookAttempted{false};
std::atomic<bool> cameraViewStackMissingLogged{false};
std::atomic<bool> localPlayerDitheringSuppressed{false};
std::atomic<LocalPlayer*> activeLocalPlayer{nullptr};
std::mutex renderedCameraOffsetMutex;
glm::vec3 renderedCameraWorldOffset{0.0f};
glm::vec3 renderedCameraForward{0.0f, 0.0f, -1.0f};
bool renderedCameraForwardValid = false;
using HitDetectEvaluateFn =
    void (*)(HitDetectSystem*, IClientInstance&, float, Actor&, LocalPlayer&, bool, HitResult&, HitResult&);
std::mutex hitDetectHookMutex;
ll::memory::FuncPtr hitDetectEvaluateTarget{};
ll::memory::FuncPtr hitDetectEvaluateOriginal{};
bool hitDetectHookAttempted = false;
bool hitDetectHookInstalled = false;
std::array<std::atomic<bool>, 2> hitDetectInvocationLogged{};
std::array<std::atomic<bool>, 2> hitDetectOffsetLogged{};
std::mutex hitDetectPickTraceMutex;
std::mutex cameraPickTargetMutex;
std::optional<struct CameraPickTarget> latestCameraPickTarget;
std::chrono::steady_clock::time_point latestCameraPickTargetUpdatedAt{};
bool cameraInteractionHooksInstalled = false;
bool cameraSelectionRenderHooksInstalled = false;
std::atomic<bool> cameraActionTargetLogged{false};
glm::vec3 hitDetectPickTraceOffset{0.0f};
std::chrono::steady_clock::time_point hitDetectPickTraceChangedAt{};
bool hitDetectPickTraceInitialized = false;
bool hitDetectPickTracePending = false;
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

void setRenderedCameraWorldOffset(glm::vec3 const& offset) {
    std::lock_guard lock(renderedCameraOffsetMutex);
    renderedCameraWorldOffset = offset;
    renderedCameraForwardValid = false;
}

void setRenderedCameraState(glm::vec3 const& offset, glm::vec3 const& forward) {
    std::lock_guard lock(renderedCameraOffsetMutex);
    renderedCameraWorldOffset = offset;
    renderedCameraForward = forward;
    renderedCameraForwardValid = true;
}

struct RenderedCameraState {
    glm::vec3 offset;
    glm::vec3 forward;
    bool forwardValid;
};

RenderedCameraState getRenderedCameraState() {
    std::lock_guard lock(renderedCameraOffsetMutex);
    return {renderedCameraWorldOffset, renderedCameraForward, renderedCameraForwardValid};
}

std::optional<CameraPickTarget> getRecentCameraPickTarget() {
    if (!enabled.load(std::memory_order_relaxed) || !firstPersonView.load(std::memory_order_relaxed)) {
        return std::nullopt;
    }

    RenderedCameraState const cameraState = getRenderedCameraState();
    if (!cameraState.forwardValid || glm::length(cameraState.offset) <= 0.001F) {
        return std::nullopt;
    }

    std::lock_guard lock(cameraPickTargetMutex);
    if (!latestCameraPickTarget
        || std::chrono::steady_clock::now() - latestCameraPickTargetUpdatedAt > std::chrono::milliseconds(150)) {
        return std::nullopt;
    }
    return latestCameraPickTarget;
}

void publishCameraPickTarget(HitResult const& hitResult) {
    std::lock_guard lock(cameraPickTargetMutex);
    if (hitResult.mType == HitResultType::Tile) {
        latestCameraPickTarget = CameraPickTarget{hitResult.mBlock, hitResult.mFacing};
    } else {
        latestCameraPickTarget.reset();
    }
    latestCameraPickTargetUpdatedAt = std::chrono::steady_clock::now();
}

void logCameraActionTarget(
    char const*        action,
    BlockPos const&    inputBlock,
    uchar              inputFace,
    CameraPickTarget const& cameraTarget
) {
    if (cameraActionTargetLogged.exchange(true, std::memory_order_relaxed)) {
        return;
    }
    FirstPersonBodyMod::getInstance().getSelf().getLogger().info(
        "Split-control block action: action={}, inputBlock={}, inputFace={}, cameraPickBlock={}, "
        "cameraPickFace={}.",
        action,
        inputBlock.toString(),
        static_cast<int>(inputFace),
        cameraTarget.block.toString(),
        static_cast<int>(cameraTarget.face)
    );
}

char const* cameraModeName(CameraMode mode) {
    switch (mode) {
    case CameraMode::Normal:
        return "Default";
    case CameraMode::LookingDown:
        return "Looking Down";
    case CameraMode::LookingUp:
        return "Looking Up";
    case CameraMode::Sneaking:
        return "Crouching (Sneak)";
    case CameraMode::Swimming:
        return "Swimming";
    case CameraMode::Elytra:
        return "Gliding (Elytra)";
    case CameraMode::Bow:
        return "Drawing Bow";
    case CameraMode::Crossbow:
        return "Crossbow Held";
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

void resetCameraOffsetState() {
    cameraOffsetTransitionInitialized = false;
    cameraLookUpInitialized = false;
    cameraLookingUp = false;
    cameraLookDownInitialized = false;
    cameraLookingDown = false;
    localPlayerDitheringSuppressed.store(false, std::memory_order_relaxed);
    lastDiagnosticCameraMode = CameraMode::Count;
    cameraDiagnosticPending = false;
    setRenderedCameraWorldOffset(glm::vec3{0.0f});
    {
        std::lock_guard lock(cameraPickTargetMutex);
        latestCameraPickTarget.reset();
        latestCameraPickTargetUpdatedAt = {};
    }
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

void hitDetectCameraOffsetDetour(
    HitDetectSystem* system,
    IClientInstance& client,
    float frameAlpha,
    Actor& cameraEntity,
    LocalPlayer& player,
    bool isPicking,
    HitResult& hitResult,
    HitResult& liquidHitResult
) {
    auto const original = reinterpret_cast<HitDetectEvaluateFn>(hitDetectEvaluateOriginal);
    if (original == nullptr) {
        FirstPersonBodyMod::getInstance().getSelf().getLogger().error(
            "The original hit-detection function is unavailable."
        );
        return;
    }

    RenderedCameraState const cameraState = getRenderedCameraState();
    glm::vec3 const offset = cameraState.offset;
    auto* const currentPlayer = activeLocalPlayer.load(std::memory_order_relaxed);
    bool const isCurrentPlayer = currentPlayer == &player;
    bool const cameraIsPlayer = currentPlayer != nullptr && &cameraEntity == static_cast<Actor*>(currentPlayer);
    bool const isFirstPerson = firstPersonView.load(std::memory_order_relaxed);
    std::size_t const pickingIndex = isPicking ? 1 : 0;
    if (!hitDetectInvocationLogged[pickingIndex].exchange(true, std::memory_order_relaxed)) {
        FirstPersonBodyMod::getInstance().getSelf().getLogger().info(
            "Hit-detection evaluate observed: picking={}, frameAlpha={}, enabled={}, firstPerson={}, "
            "playerMatch={}, cameraIsPlayer={}, offset=({}, {}, {}).",
            isPicking,
            frameAlpha,
            enabled.load(std::memory_order_relaxed),
            isFirstPerson,
            isCurrentPlayer,
            cameraIsPlayer,
            offset.x,
            offset.y,
            offset.z
        );
    }
    if (!enabled.load(std::memory_order_relaxed) || !isFirstPerson || !isCurrentPlayer || !cameraIsPlayer
        || !std::isfinite(offset.x) || !std::isfinite(offset.y)
        || !std::isfinite(offset.z) || glm::length(offset) <= 0.001F) {
        original(system, client, frameAlpha, cameraEntity, player, isPicking, hitResult, liquidHitResult);
        return;
    }

    Vec3 const interpolatedPlayerPosition = player.getInterpolatedPosition(frameAlpha);
    auto const vanillaOffsetComponent =
        player.getEntityContext().tryGetComponent<VanillaOffsetComponent>();
    static std::atomic<bool> vanillaOffsetComponentMissingLogged{false};
    if (!vanillaOffsetComponent) {
        if (!vanillaOffsetComponentMissingLogged.exchange(true, std::memory_order_relaxed)) {
            FirstPersonBodyMod::getInstance().getSelf().getLogger().error(
                "The local player has no VanillaOffsetComponent; camera-offset picking is unavailable."
            );
        }
        original(system, client, frameAlpha, cameraEntity, player, isPicking, hitResult, liquidHitResult);
        return;
    }

    float const offsetAlpha = std::clamp(frameAlpha, 0.0F, 1.0F);
    Vec3 const previousVanillaOffset = vanillaOffsetComponent->mPreviousOffset.get();
    Vec3 const currentVanillaOffset = vanillaOffsetComponent->mCurrentOffset.get();
    Vec3 const vanillaCameraOffset{
        previousVanillaOffset.x + (currentVanillaOffset.x - previousVanillaOffset.x) * offsetAlpha,
        previousVanillaOffset.y + (currentVanillaOffset.y - previousVanillaOffset.y) * offsetAlpha,
        previousVanillaOffset.z + (currentVanillaOffset.z - previousVanillaOffset.z) * offsetAlpha
    };
    Vec3 const vanillaCameraOrigin{
        interpolatedPlayerPosition.x + vanillaCameraOffset.x,
        interpolatedPlayerPosition.y + vanillaCameraOffset.y,
        interpolatedPlayerPosition.z + vanillaCameraOffset.z
    };
    Vec3 const expectedRayOrigin{
        vanillaCameraOrigin.x + offset.x,
        vanillaCameraOrigin.y + offset.y,
        vanillaCameraOrigin.z + offset.z
    };
    original(system, client, frameAlpha, cameraEntity, player, isPicking, hitResult, liquidHitResult);
    auto* const blockSource = client.getRegion();
    glm::vec3 rayDirection = cameraState.forward;
    float const directionLength = glm::length(rayDirection);
    constexpr float extraCameraOffsetReach = 2.5F;
    float const range = (isPicking ? system->mPickRange : system->mInteractRange) + extraCameraOffsetReach;
    if (cameraState.forwardValid && blockSource != nullptr
        && std::isfinite(directionLength) && directionLength > 0.001F
        && std::isfinite(range) && range > 0.0F) {
        rayDirection /= directionLength;
        Vec3 const rayEnd{
            expectedRayOrigin.x + rayDirection.x * range,
            expectedRayOrigin.y + rayDirection.y * range,
            expectedRayOrigin.z + rayDirection.z * range
        };
        int const maxDistance = static_cast<int>(std::ceil(range));
        auto const shouldCheckBlock = [](BlockSource const&, Block const&, bool) { return true; };
        HitResult const originalHit = hitResult;
        HitResult cameraHit = blockSource->clip(
            expectedRayOrigin,
            rayEnd,
            false,
            ShapeType::Outline,
            maxDistance,
            false,
            false,
            &player,
            shouldCheckBlock,
            false
        );
        HitResult cameraLiquidHit = blockSource->clip(
            expectedRayOrigin,
            rayEnd,
            true,
            ShapeType::Outline,
            maxDistance,
            false,
            false,
            &player,
            shouldCheckBlock,
            true
        );
        Actor* const originalEntity = originalHit.mType == HitResultType::Entity ? originalHit.getEntity() : nullptr;
        if (originalEntity != nullptr) {
            AABBHitResult const entityIntersection = originalHit.mEntityAABB.clip(expectedRayOrigin, rayEnd);
            float const blockDistance = cameraHit.mType == HitResultType::Tile
                ? glm::length(glm::vec3{
                      cameraHit.mPos.x - expectedRayOrigin.x,
                      cameraHit.mPos.y - expectedRayOrigin.y,
                      cameraHit.mPos.z - expectedRayOrigin.z
                  })
                : range + 1.0F;
            float const entityDistance = entityIntersection.mIsHit
                ? glm::length(glm::vec3{
                      entityIntersection.mPos.x - expectedRayOrigin.x,
                      entityIntersection.mPos.y - expectedRayOrigin.y,
                      entityIntersection.mPos.z - expectedRayOrigin.z
                  })
                : range + 1.0F;
            if (entityIntersection.mIsHit && entityDistance < blockDistance) {
                cameraHit = HitResult(
                    expectedRayOrigin,
                    Vec3{rayDirection.x * range, rayDirection.y * range, rayDirection.z * range},
                    *originalEntity,
                    entityIntersection.mPos,
                    originalHit.mEntityAABB
                );
            }
        }
        hitResult = cameraHit;
        liquidHitResult = cameraLiquidHit;
        if (isPicking) {
            publishCameraPickTarget(cameraHit);
        }
    }
    if (!hitDetectOffsetLogged[pickingIndex].exchange(true, std::memory_order_relaxed)) {
        FirstPersonBodyMod::getInstance().getSelf().getLogger().info(
            "Hit-detection camera ray observed: picking={}, frameAlpha={}, range={}, expectedOrigin=({}, {}, {}), "
            "playerOrigin=({}, {}, {}), vanillaCameraOffset=({}, {}, {}), resultStart=({}, {}, {}), "
            "hitType={}, liquidHitType={}.",
            isPicking,
            frameAlpha,
            range,
            expectedRayOrigin.x,
            expectedRayOrigin.y,
            expectedRayOrigin.z,
            interpolatedPlayerPosition.x,
            interpolatedPlayerPosition.y,
            interpolatedPlayerPosition.z,
            vanillaCameraOffset.x,
            vanillaCameraOffset.y,
            vanillaCameraOffset.z,
            hitResult.mStartPos.x,
            hitResult.mStartPos.y,
            hitResult.mStartPos.z,
            static_cast<int>(hitResult.mType),
            static_cast<int>(liquidHitResult.mType)
        );
    }

    if (isPicking) {
        bool logPickTrace = false;
        auto const now = std::chrono::steady_clock::now();
        {
            std::lock_guard lock(hitDetectPickTraceMutex);
            if (!hitDetectPickTraceInitialized
                || glm::length(offset - hitDetectPickTraceOffset) > 0.005F) {
                hitDetectPickTraceOffset = offset;
                hitDetectPickTraceChangedAt = now;
                hitDetectPickTraceInitialized = true;
                hitDetectPickTracePending = true;
            } else if (hitDetectPickTracePending
                       && std::chrono::duration<float>(now - hitDetectPickTraceChangedAt).count() >= 0.5F) {
                hitDetectPickTracePending = false;
                logPickTrace = true;
            }
        }

        if (logPickTrace) {
            glm::vec3 rayDirection{
                hitResult.mRayDir.x,
                hitResult.mRayDir.y,
                hitResult.mRayDir.z
            };
            float const rayDirectionLength = glm::length(rayDirection);
            if (rayDirectionLength > 0.001F) {
                rayDirection /= rayDirectionLength;
            }
            float const directionAlignment = cameraState.forwardValid
                ? glm::dot(rayDirection, cameraState.forward)
                : 0.0F;
            FirstPersonBodyMod::getInstance().getSelf().getLogger().info(
                "Stable pick result: offset=({}, {}, {}), frameAlpha={}, expectedOrigin=({}, {}, {}), "
                "rayStart=({}, {}, {}), viewForward=({}, {}, {}), rayDirUnit=({}, {}, {}), "
                "directionDot={}, type={}, block={}, hitPos=({}, {}, {}).",
                offset.x,
                offset.y,
                offset.z,
                frameAlpha,
                expectedRayOrigin.x,
                expectedRayOrigin.y,
                expectedRayOrigin.z,
                hitResult.mStartPos.x,
                hitResult.mStartPos.y,
                hitResult.mStartPos.z,
                cameraState.forward.x,
                cameraState.forward.y,
                cameraState.forward.z,
                rayDirection.x,
                rayDirection.y,
                rayDirection.z,
                directionAlignment,
                static_cast<int>(hitResult.mType),
                hitResult.mBlock.toString(),
                hitResult.mPos.x,
                hitResult.mPos.y,
                hitResult.mPos.z
            );
        }
    }
}

LL_TYPE_INSTANCE_HOOK(
    GameModeCameraOffsetStartDestroyBlockHook,
    ll::memory::HookPriority::High,
    GameMode,
    &GameMode::$startDestroyBlock,
    bool,
    BlockPos const& pos,
    uchar face,
    bool& hasDestroyedBlock
) {
    auto const cameraTarget = getRecentCameraPickTarget();
    if (cameraTarget) {
        logCameraActionTarget("start", pos, face, *cameraTarget);
        return origin(cameraTarget->block, cameraTarget->face, hasDestroyedBlock);
    }
    return origin(pos, face, hasDestroyedBlock);
}

LL_TYPE_INSTANCE_HOOK(
    SurvivalModeCameraOffsetStartDestroyBlockHook,
    ll::memory::HookPriority::High,
    SurvivalMode,
    &SurvivalMode::$startDestroyBlock,
    bool,
    BlockPos const& pos,
    uchar face,
    bool& hasDestroyedBlock
) {
    auto const cameraTarget = getRecentCameraPickTarget();
    if (cameraTarget) {
        logCameraActionTarget("survival-start", pos, face, *cameraTarget);
        return origin(cameraTarget->block, cameraTarget->face, hasDestroyedBlock);
    }
    return origin(pos, face, hasDestroyedBlock);
}

LL_TYPE_INSTANCE_HOOK(
    GameModeCameraOffsetContinueDestroyBlockHook,
    ll::memory::HookPriority::High,
    GameMode,
    &GameMode::$continueDestroyBlock,
    bool,
    BlockPos const& pos,
    uchar face,
    Vec3 const& playerPos,
    bool& hasDestroyedBlock
) {
    auto const cameraTarget = getRecentCameraPickTarget();
    if (cameraTarget) {
        logCameraActionTarget("continue", pos, face, *cameraTarget);
        return origin(cameraTarget->block, cameraTarget->face, playerPos, hasDestroyedBlock);
    }
    return origin(pos, face, playerPos, hasDestroyedBlock);
}

LL_TYPE_INSTANCE_HOOK(
    GameModeCameraOffsetStopDestroyBlockHook,
    ll::memory::HookPriority::High,
    GameMode,
    &GameMode::$stopDestroyBlock,
    void,
    BlockPos const& pos
) {
    auto const cameraTarget = getRecentCameraPickTarget();
    if (cameraTarget) {
        origin(cameraTarget->block);
        return;
    }
    origin(pos);
}

LL_TYPE_INSTANCE_HOOK(
    CameraOffsetBlockOutlineHook,
    ll::memory::HookPriority::High,
    LevelRendererPlayer,
    &LevelRendererPlayer::_renderOutlineSelection,
    void,
    BaseActorRenderContext& renderContext,
    Block const& block,
    BlockSource& region,
    BlockPos const& pos
) {
    auto const cameraTarget = getRecentCameraPickTarget();
    if (cameraTarget) {
        Block const& targetBlock = region.getBlock(cameraTarget->block);
        origin(renderContext, targetBlock, region, cameraTarget->block);
        return;
    }
    origin(renderContext, block, region, pos);
}

bool installCameraSelectionRenderHooks() {
    if (cameraSelectionRenderHooksInstalled) {
        return true;
    }
    if (CameraOffsetBlockOutlineHook::hook() != 0) {
        FirstPersonBodyMod::getInstance().getSelf().getLogger().error(
            "Could not install the camera-target block-outline hook."
        );
        return false;
    }
    cameraSelectionRenderHooksInstalled = true;
    FirstPersonBodyMod::getInstance().getSelf().getLogger().info(
        "Camera-target block selection render hooks installed."
    );
    return true;
}

bool removeCameraSelectionRenderHooks() {
    if (!cameraSelectionRenderHooksInstalled) {
        return true;
    }
    bool const removed = CameraOffsetBlockOutlineHook::unhook();
    if (removed) {
        cameraSelectionRenderHooksInstalled = false;
    }
    return removed;
}

bool installCameraInteractionHooks() {
    if (cameraInteractionHooksInstalled) {
        return true;
    }

    if (GameModeCameraOffsetStartDestroyBlockHook::hook() != 0) {
        FirstPersonBodyMod::getInstance().getSelf().getLogger().error(
            "Could not install the GameMode block-start hook."
        );
        return false;
    }
    if (SurvivalModeCameraOffsetStartDestroyBlockHook::hook() != 0) {
        FirstPersonBodyMod::getInstance().getSelf().getLogger().error(
            "Could not install the SurvivalMode block-start hook."
        );
        if (!GameModeCameraOffsetStartDestroyBlockHook::unhook()) {
            FirstPersonBodyMod::getInstance().getSelf().getLogger().error(
                "Could not roll back the GameMode block-start hook."
            );
        }
        return false;
    }
    if (GameModeCameraOffsetContinueDestroyBlockHook::hook() != 0) {
        FirstPersonBodyMod::getInstance().getSelf().getLogger().error(
            "Could not install the GameMode block-continue hook."
        );
        if (!SurvivalModeCameraOffsetStartDestroyBlockHook::unhook()) {
            FirstPersonBodyMod::getInstance().getSelf().getLogger().error(
                "Could not roll back the SurvivalMode block-start hook."
            );
        }
        if (!GameModeCameraOffsetStartDestroyBlockHook::unhook()) {
            FirstPersonBodyMod::getInstance().getSelf().getLogger().error(
                "Could not roll back the GameMode block-start hook."
            );
        }
        return false;
    }
    if (GameModeCameraOffsetStopDestroyBlockHook::hook() != 0) {
        FirstPersonBodyMod::getInstance().getSelf().getLogger().error(
            "Could not install the GameMode block-stop hook."
        );
        if (!GameModeCameraOffsetContinueDestroyBlockHook::unhook()) {
            FirstPersonBodyMod::getInstance().getSelf().getLogger().error(
                "Could not roll back the GameMode block-continue hook."
            );
        }
        if (!SurvivalModeCameraOffsetStartDestroyBlockHook::unhook()) {
            FirstPersonBodyMod::getInstance().getSelf().getLogger().error(
                "Could not roll back the SurvivalMode block-start hook."
            );
        }
        if (!GameModeCameraOffsetStartDestroyBlockHook::unhook()) {
            FirstPersonBodyMod::getInstance().getSelf().getLogger().error(
                "Could not roll back the GameMode block-start hook."
            );
        }
        return false;
    }

    cameraInteractionHooksInstalled = true;
    FirstPersonBodyMod::getInstance().getSelf().getLogger().info(
        "Camera-offset split-control block interaction hooks installed."
    );
    return true;
}

bool removeCameraInteractionHooks() {
    if (!cameraInteractionHooksInstalled) {
        return true;
    }

    bool const stopRemoved = GameModeCameraOffsetStopDestroyBlockHook::unhook();
    bool const continueRemoved = GameModeCameraOffsetContinueDestroyBlockHook::unhook();
    bool const survivalStartRemoved = SurvivalModeCameraOffsetStartDestroyBlockHook::unhook();
    bool const startRemoved = GameModeCameraOffsetStartDestroyBlockHook::unhook();
    bool const removed = stopRemoved && continueRemoved && survivalStartRemoved && startRemoved;
    if (removed) {
        cameraInteractionHooksInstalled = false;
    }
    return removed;
}

__declspec(noinline) void hitDetectEvaluateVtableProbe(
    HitDetectSystem* system,
    IClientInstance& client,
    float frameAlpha,
    Actor& cameraEntity,
    LocalPlayer& player,
    bool isPicking,
    HitResult& hitResult,
    HitResult& liquidHitResult
) {
    system->_evaluateType(client, frameAlpha, cameraEntity, player, isPicking, hitResult, liquidHitResult);
}

std::optional<std::size_t> hitDetectEvaluateVtableSlot() {
    auto const* code = static_cast<std::uint8_t const*>(
        ll::memory::toFuncPtr(&hitDetectEvaluateVtableProbe)
    );
    if (code == nullptr) {
        return std::nullopt;
    }

    for (std::size_t i = 0; i < 4 && code[0] == 0xE9; ++i) {
        std::int32_t relativeOffset{};
        std::memcpy(&relativeOffset, code + 1, sizeof(relativeOffset));
        code += 5 + relativeOffset;
    }

    for (std::size_t i = 0; i + 7 <= 32; ++i) {
        if (code[i] != 0x48 || code[i + 1] != 0x8B || code[i + 2] != 0x01 || code[i + 3] != 0x48) {
            continue;
        }

        if (code[i + 4] == 0xFF && code[i + 5] == 0x60) {
            auto const byteOffset = static_cast<std::int8_t>(code[i + 6]);
            if (byteOffset >= 0 && byteOffset % static_cast<std::int8_t>(sizeof(void*)) == 0) {
                return static_cast<std::size_t>(byteOffset) / sizeof(void*);
            }
        }
        if (i + 10 <= 32 && code[i + 4] == 0x8B && code[i + 5] == 0x80) {
            std::int32_t byteOffset{};
            std::memcpy(&byteOffset, code + i + 6, sizeof(byteOffset));
            if (byteOffset >= 0 && byteOffset % static_cast<std::int32_t>(sizeof(void*)) == 0) {
                return static_cast<std::size_t>(byteOffset) / sizeof(void*);
            }
        }
    }
    return ll::memory::getVtableIndex(ll::memory::toFuncPtr(&hitDetectEvaluateVtableProbe));
}

bool installHitDetectCameraOffsetHook(HitDetectSystem* system) {
    if (system == nullptr) {
        return false;
    }

    std::lock_guard lock(hitDetectHookMutex);
    if (hitDetectHookInstalled) {
        return true;
    }
    if (hitDetectHookAttempted) {
        return false;
    }
    hitDetectHookAttempted = true;

    auto const vtableIndex = hitDetectEvaluateVtableSlot();
    if (!vtableIndex) {
        FirstPersonBodyMod::getInstance().getSelf().getLogger().error(
            "Could not determine the hit-detection vtable slot."
        );
        return false;
    }

    auto const vtable = *reinterpret_cast<ll::memory::FuncPtr**>(system);
    hitDetectEvaluateTarget = vtable[*vtableIndex];
    if (hitDetectEvaluateTarget == nullptr
        || ll::memory::hook(
               hitDetectEvaluateTarget,
               reinterpret_cast<ll::memory::FuncPtr>(&hitDetectCameraOffsetDetour),
               &hitDetectEvaluateOriginal,
               ll::memory::HookPriority::High
           )
            != 0) {
        hitDetectEvaluateTarget = nullptr;
        hitDetectEvaluateOriginal = nullptr;
        FirstPersonBodyMod::getInstance().getSelf().getLogger().error(
            "Could not install the camera-offset hit-detection hook."
        );
        return false;
    }

    hitDetectHookInstalled = true;
    FirstPersonBodyMod::getInstance().getSelf().getLogger().info(
        "Camera-offset hit-detection hook installed at vtable slot {}.",
        *vtableIndex
    );
    return true;
}

bool removeHitDetectCameraOffsetHook() {
    std::lock_guard lock(hitDetectHookMutex);
    if (!hitDetectHookInstalled) {
        hitDetectHookAttempted = false;
        return true;
    }

    bool const removed = ll::memory::unhook(
        hitDetectEvaluateTarget,
        reinterpret_cast<ll::memory::FuncPtr>(&hitDetectCameraOffsetDetour)
    );
    if (removed) {
        hitDetectEvaluateTarget = nullptr;
        hitDetectEvaluateOriginal = nullptr;
        hitDetectHookAttempted = false;
        hitDetectHookInstalled = false;
    }
    return removed;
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
        installHitDetectCameraOffsetHook(mClientInstance.getHitDetectSystem());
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
        CameraOffset requestedOffset{
            selectedPosition.vertical,
            selectedPosition.forward,
            selectedPosition.left
        };
        auto const now = std::chrono::steady_clock::now();
        CameraOffset offset = smoothCameraOffset(requestedOffset, now);
        glm::vec3 right = camera.mRight.get();
        right.y = 0.0f;
        float rightLength = std::sqrt(right.x * right.x + right.z * right.z);
        glm::vec3 horizontalRight{0.0f};
        glm::vec3 horizontalForward{0.0f};
        if (rightLength > 0.001f) {
            horizontalRight = right / rightLength;
            horizontalForward = glm::cross(glm::vec3{0.0f, 1.0f, 0.0f}, horizontalRight);
            glm::vec3 viewHorizontal{viewDirection.x, 0.0f, viewDirection.z};
            float const viewHorizontalLength = glm::length(viewHorizontal);
            if (viewHorizontalLength > 0.1f) {
                viewHorizontal /= viewHorizontalLength;
                if (glm::dot(horizontalForward, viewHorizontal) < 0.0f) {
                    horizontalForward = -horizontalForward;
                }
            }
        }
        glm::vec3 forwardOffset{0.0f};
        if (std::abs(offset.forward) > 0.001f && rightLength > 0.001f) {
            forwardOffset = horizontalForward * offset.forward;
        }
        glm::vec3 leftOffset{0.0f};
        if (std::abs(offset.left) > 0.001f && rightLength > 0.001f) {
            leftOffset = horizontalRight * offset.left;
        }
        glm::vec3 worldOffset{
            forwardOffset.x + leftOffset.x,
            forwardOffset.y + offset.vertical + leftOffset.y,
            forwardOffset.z + leftOffset.z
        };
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
            setRenderedCameraWorldOffset(glm::vec3{0.0f});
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
            setRenderedCameraState(worldOffset, viewDirection);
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
        if (version == 7) {
            positions = data.find("cameraPositions");
            auto basePositions = data.find("cameraBasePositions");
            if (positions != data.end() && positions->is_array()
                && basePositions != data.end() && basePositions->is_array()) {
                for (std::size_t i = 0; i < cameraModeCount; ++i) {
                    if (i >= positions->size() || i >= basePositions->size()
                        || !(*positions)[i].is_object() || !(*basePositions)[i].is_object()) {
                        continue;
                    }
                    for (char const* axis : {"vertical", "forward", "left"}) {
                        float const adjustment = (*positions)[i].value(axis, 0.0F);
                        float const baseline = (*basePositions)[i].value(axis, 0.0F);
                        (*positions)[i][axis] = adjustment + baseline;
                    }
                }
            }
        }
        if (version == 7 || version == 8) {
            positions = data.find("cameraPositions");
            if (positions != data.end() && positions->is_array()) {
                for (std::size_t i = 0; i < cameraModeCount && i < positions->size(); ++i) {
                    if (!(*positions)[i].is_object()) {
                        continue;
                    }
                    auto& position = (*positions)[i];
                    bool const isZero =
                        std::abs(position.value("vertical", 0.0F)) <= 0.0001F
                        && std::abs(position.value("forward", 0.0F)) <= 0.0001F
                        && std::abs(position.value("left", 0.0F)) <= 0.0001F;
                    if (isZero) {
                        auto const& defaults = config.cameraPositions[i];
                        position["vertical"] = defaults.vertical;
                        position["forward"] = defaults.forward;
                        position["left"] = defaults.left;
                    }
                }
            }
        }
        if (version < 13) {
            positions = data.find("cameraPositions");
            if (positions != data.end() && positions->is_array()) {
                auto updateLegacyTemplate = [&](CameraMode mode, CameraPosition oldPosition) {
                    std::size_t const index = static_cast<std::size_t>(mode);
                    if (index >= positions->size() || !(*positions)[index].is_object()) {
                        return;
                    }
                    auto& savedPosition = (*positions)[index];
                    CameraPosition const& newPosition = config.cameraPositions[index];
                    auto migrateAxis = [&](char const* axis, float oldValue, float newValue) {
                        if (std::abs(savedPosition.value(axis, 0.0F) - oldValue) <= 0.0001F) {
                            savedPosition[axis] = newValue;
                        }
                    };
                    migrateAxis("vertical", oldPosition.vertical, newPosition.vertical);
                    migrateAxis("forward", oldPosition.forward, newPosition.forward);
                    migrateAxis("left", oldPosition.left, newPosition.left);
                };
                updateLegacyTemplate(CameraMode::Elytra, {-0.3F, 1.3F, 0.0F});
                updateLegacyTemplate(CameraMode::Bow, {0.0F, -0.5F, 0.6F});
                if (version <= 10) {
                    updateLegacyTemplate(CameraMode::Crossbow, {0.3F, 0.0F, 0.0F});
                } else {
                    updateLegacyTemplate(CameraMode::Crossbow, {0.3F, 0.4F, -0.4F});
                }
            }
        }
        data.erase("cameraBasePositions");
        data.erase("cameraCollision");
        return ll::config::defaultConfigUpdater(config, data);
    };
    bool needsSave = !ll::config::loadConfig(mConfig, sourceConfigPath, migrateConfig);
    needsSave = needsSave || migrateLegacyConfig;

    needsSave = needsSave || mConfig.version != 13;
    mConfig.version = 13;
    if (mConfig.menuKey < 0) {
        mConfig.menuKey = 0x76;
        needsSave = true;
    }
    if (mConfig.uiThemeColor < 0 || mConfig.uiThemeColor >= 8) {
        mConfig.uiThemeColor = 0;
        needsSave = true;
    }
    auto normalizePositions = [&needsSave](auto& positions) {
        for (auto& position : positions) {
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
    };
    normalizePositions(mConfig.cameraPositions);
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
    settings.version = 13;
    if (settings.menuKey < 0) {
        settings.menuKey = 0x76;
    }
    if (settings.uiThemeColor < 0 || settings.uiThemeColor >= 8) {
        settings.uiThemeColor = 0;
    }
    auto normalizePositions = [](auto& positions) {
        for (auto& position : positions) {
            position.vertical = std::clamp(std::isfinite(position.vertical) ? position.vertical : 0.0F, -3.0F, 3.0F);
            position.forward = std::clamp(std::isfinite(position.forward) ? position.forward : 0.0F, -3.0F, 3.0F);
            position.left = std::clamp(std::isfinite(position.left) ? position.left : 0.0F, -3.0F, 3.0F);
        }
    };
    normalizePositions(settings.cameraPositions);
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
    if (!installCameraInteractionHooks()) {
        getSelf().getLogger().error(
            "Camera-offset split-control block interactions will remain vanilla."
        );
    }
    if (!installCameraSelectionRenderHooks()) {
        getSelf().getLogger().error(
            "Camera-offset block selection visuals will remain vanilla."
        );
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
        bool hitDetectHookRemoved = removeHitDetectCameraOffsetHook();
        bool cameraInteractionHooksRemoved = removeCameraInteractionHooks();
        bool cameraSelectionRenderHooksRemoved = removeCameraSelectionRenderHooks();
        bool cameraHookRemoved = FirstPersonViewHook::unhook();
        bool itemHookRemoved = VanillaFirstPersonItemsHook::unhook();
        bool ditheringHookRemoved = FirstPersonDitheringHook::unhook();
        bool legacyHeadHookRemoved = HideFirstPersonHeadHook::unhook();
        bool v2HeadHookRemoved = DataDrivenRendererV2ActorSubmitHook::unhook();
        bool v2FrameHookRemoved = DataDrivenRendererV2FrameHook::unhook();
        if (!hitDetectHookRemoved || !cameraInteractionHooksRemoved || !cameraSelectionRenderHooksRemoved
            || !cameraHookRemoved
            || !itemHookRemoved || !ditheringHookRemoved
            || !legacyHeadHookRemoved || !v2HeadHookRemoved || !v2FrameHookRemoved) {
            getSelf().getLogger().error("Failed to remove one or more Better First Person hooks.");
            return false;
        }
        restoreHiddenV2Parts();
    }
    mHookInstalled = false;
    firstPersonView.store(false, std::memory_order_relaxed);
    setRenderedCameraWorldOffset(glm::vec3{0.0f});
    if (!removeRenderPlayerModelHook()) {
        getSelf().getLogger().error("Failed to remove the local player model visibility hook.");
        return false;
    }
    return true;
}

} // namespace first_person_body

LL_REGISTER_MOD(first_person_body::FirstPersonBodyMod, first_person_body::FirstPersonBodyMod::getInstance());
