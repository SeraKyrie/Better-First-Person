#include "mod/FirstPersonBody.h"
#include "mod/ActionsAndStuffCompatibility.h"
#include "mod/SettingsMenu.h"

#include "ll/api/Config.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/memory/Memory.h"
#include "ll/api/mod/RegisterHelper.h"
#include "mc/client/model/models/Model.h"
#include "mc/client/model/models/DataDrivenGeometry.h"
#include "mc/client/model/models/SkinnedMesh.h"
#include "mc/client/model/models/SkinnedMeshGroup.h"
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
#include "mc/common/FacingID.h"
#include "mc/deps/ecs/gamerefs_entity/EntityContext.h"
#include "mc/network/LoopbackPacketSender.h"
#include "mc/network/MinecraftPacketIds.h"
#include "mc/network/packet/InventoryTransactionPacket.h"
#include "mc/entity/components/VanillaOffsetComponent.h"
#include "mc/deps/shared_types/v1_21_100/camera/PlayerViewMode.h"
#include "mc/deps/core/math/Vec3.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/renderer/Camera.h"
#include "mc/util/MolangScriptArg.h"
#include "mc/util/MolangVariableMap.h"
#include "mc/util/molang/ExpressionNode.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/ShapeType.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/gamemode/GameMode.h"
#include "mc/world/gamemode/SurvivalMode.h"
#include "mc/world/actor/RenderParams.h"
#include "mc/world/actor/animation/AnimationComponent.h"
#include "mc/world/actor/animation/BoneOrientation.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/inventory/transaction/ComplexInventoryTransaction.h"
#include "mc/world/inventory/transaction/ItemUseInventoryTransaction.h"
#include "mc/world/phys/HitResult.h"
#include "mc/world/gamemode/InteractionResult.h"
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
#include <tuple>
#include <unordered_map>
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

struct CameraPlacementTarget {
    BlockPos block;
    uchar face;
    Vec3 hit;
    Block const* targetBlock;
};

struct CameraPlacementPacketDecision {
    BlockPos inputBlock;
    uchar inputFace;
    std::optional<CameraPlacementTarget> cameraTarget;
    std::chrono::steady_clock::time_point createdAt;
};

std::atomic<bool> firstPersonView{false};
std::atomic<bool> enabled{true};
std::atomic<bool> renderHookAttempted{false};
std::atomic<bool> cameraViewStackMissingLogged{false};
std::atomic<bool> localPlayerDitheringSuppressed{false};
std::atomic<LocalPlayer*> activeLocalPlayer{nullptr};
void setFirstPersonMolangVariable(Actor& actor, bool isFirstPerson) {
    static HashedString const variableName{"variable.bfp_first_person"};
    MolangScriptArg value{isFirstPerson ? 1.0F : 0.0F};
    actor.mMolangVariables.get().setMolangVariable(variableName, value);
}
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
std::optional<struct CameraPickTarget> lockedCameraPickTarget;
std::chrono::steady_clock::time_point latestCameraPickTargetUpdatedAt{};
std::mutex cameraPlacementTargetMutex;
std::optional<CameraPlacementTarget> latestCameraPlacementTarget;
std::chrono::steady_clock::time_point latestCameraPlacementTargetUpdatedAt{};
std::mutex cameraPlacementPacketDecisionMutex;
std::optional<CameraPlacementPacketDecision> pendingCameraPlacementPacketDecision;
bool cameraInteractionHooksInstalled = false;
bool cameraPlacementHooksInstalled = false;
bool cameraPlacementTransactionHookInstalled = false;
bool cameraSelectionRenderHooksInstalled = false;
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

std::optional<CameraPickTarget> getLatestCameraPickTarget() {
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

std::optional<CameraPlacementTarget> getLatestCameraPlacementTarget() {
    if (!enabled.load(std::memory_order_relaxed) || !firstPersonView.load(std::memory_order_relaxed)) {
        return std::nullopt;
    }

    RenderedCameraState const cameraState = getRenderedCameraState();
    if (!cameraState.forwardValid || glm::length(cameraState.offset) <= 0.001F) {
        return std::nullopt;
    }

    std::lock_guard lock(cameraPlacementTargetMutex);
    if (!latestCameraPlacementTarget
        || std::chrono::steady_clock::now() - latestCameraPlacementTargetUpdatedAt > std::chrono::milliseconds(150)) {
        return std::nullopt;
    }
    return latestCameraPlacementTarget;
}

std::optional<CameraPickTarget> getRecentCameraPickTarget() {
    if (!enabled.load(std::memory_order_relaxed) || !firstPersonView.load(std::memory_order_relaxed)) {
        return std::nullopt;
    }

    {
        std::lock_guard lock(cameraPickTargetMutex);
        if (lockedCameraPickTarget) {
            return lockedCameraPickTarget;
        }
    }

    return getLatestCameraPickTarget();
}

bool isCameraOffsetTargetingActive() {
    if (!enabled.load(std::memory_order_relaxed) || !firstPersonView.load(std::memory_order_relaxed)) {
        return false;
    }
    RenderedCameraState const cameraState = getRenderedCameraState();
    return cameraState.forwardValid && glm::length(cameraState.offset) > 0.001F;
}

void lockCameraPickTarget(CameraPickTarget const& target) {
    std::lock_guard lock(cameraPickTargetMutex);
    lockedCameraPickTarget = target;
}

void clearLockedCameraPickTarget() {
    std::lock_guard lock(cameraPickTargetMutex);
    lockedCameraPickTarget.reset();
}

void publishCameraPickTarget(HitResult const& hitResult) {
    std::lock_guard lock(cameraPickTargetMutex);
    auto const now = std::chrono::steady_clock::now();
    if (hitResult.mType == HitResultType::Tile) {
        latestCameraPickTarget = CameraPickTarget{hitResult.mBlock, hitResult.mFacing};
    } else {
        latestCameraPickTarget.reset();
    }
    latestCameraPickTargetUpdatedAt = now;
}

void publishCameraPlacementTarget(HitResult const& hitResult, BlockSource& blockSource) {
    std::lock_guard lock(cameraPlacementTargetMutex);
    if (hitResult.mType == HitResultType::Tile) {
        latestCameraPlacementTarget = CameraPlacementTarget{
            hitResult.mBlock,
            hitResult.mFacing,
            hitResult.mPos,
            &blockSource.getBlock(hitResult.mBlock)
        };
    } else {
        latestCameraPlacementTarget.reset();
    }
    latestCameraPlacementTargetUpdatedAt = std::chrono::steady_clock::now();
}

void recordCameraPlacementPacketDecision(
    BlockPos const& inputBlock,
    uchar inputFace,
    std::optional<CameraPlacementTarget> cameraTarget
) {
    std::lock_guard lock(cameraPlacementPacketDecisionMutex);
    pendingCameraPlacementPacketDecision = CameraPlacementPacketDecision{
        inputBlock,
        inputFace,
        std::move(cameraTarget),
        std::chrono::steady_clock::now()
    };
}

std::optional<CameraPlacementPacketDecision> consumeCameraPlacementPacketDecision(
    BlockPos const& inputBlock,
    uchar inputFace
) {
    std::lock_guard lock(cameraPlacementPacketDecisionMutex);
    if (!pendingCameraPlacementPacketDecision) {
        return std::nullopt;
    }

    CameraPlacementPacketDecision decision = std::move(*pendingCameraPlacementPacketDecision);
    pendingCameraPlacementPacketDecision.reset();
    if (std::chrono::steady_clock::now() - decision.createdAt > std::chrono::milliseconds(150)
        || decision.inputBlock.x != inputBlock.x
        || decision.inputBlock.y != inputBlock.y
        || decision.inputBlock.z != inputBlock.z
        || decision.inputFace != inputFace) {
        return std::nullopt;
    }
    return decision;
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
        lockedCameraPickTarget.reset();
        latestCameraPickTargetUpdatedAt = {};
    }
    {
        std::lock_guard lock(cameraPlacementTargetMutex);
        latestCameraPlacementTarget.reset();
        latestCameraPlacementTargetUpdatedAt = {};
    }
    {
        std::lock_guard lock(cameraPlacementPacketDecisionMutex);
        pendingCameraPlacementPacketDecision.reset();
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
    std::shared_ptr<RenderController> controller;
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
std::vector<HiddenVisibilityRuleState> hiddenV2VisibilityRules;
std::unordered_set<ModelPart*> hiddenV2PartSet;
std::shared_ptr<ActorRenderer> hiddenV2Renderer;
std::vector<HiddenBoneMatrixState> hiddenV2BoneMatrices;
std::unordered_set<Matrix*> hiddenV2BoneMatrixSet;
ControllerVisibilityStateSet hiddenV2ControllerVisibility;
std::atomic_bool skinLayers3DCompatibilityLogged{};
std::atomic_bool skinLayers3DHeadlessControllerLogged{};
std::atomic_bool skinLayers3DGeometryDiagnosticLogged{};
std::atomic_bool skinLayers3DLegacyRenderTraceLogged{};
std::atomic_bool skinLayers3DV2RenderTraceLogged{};
std::atomic_bool skinLayers3DSkinnedMeshGroupsLogged{};
std::atomic_bool skinLayers3DPostV2FrameGroupsLogged{};
std::atomic_bool skinLayers3DV2FrameControllerEntriesLogged{};
bool skinLayerMeshDrawHookInstalled = false;
std::atomic_bool firstUnregisteredSkinLayerMeshDrawAfterRegistrationLogged{};

struct SkinLayerMeshDrawInfo {
    std::string geometryName;
    size_t      groupIndex;
    size_t      meshIndex;
    size_t      headPartCount;
    size_t      otherPartCount;
    std::string headPartNames;
};

std::mutex skinLayerMeshDrawInfoMutex;
Model const* registeredSkinLayerGroupModel = nullptr;
std::unordered_map<SkinnedMesh const*, SkinLayerMeshDrawInfo> skinLayerMeshDrawInfo;
std::unordered_set<SkinnedMesh const*> loggedSkinLayerMeshDraws;

bool isHeadVisibilityPart(std::string const& name) {
    return name.find("head") != std::string::npos || name.find("hat") != std::string::npos
        || name.find("helmet") != std::string::npos;
}

void logHeadPartSuppressionState(
    char const* renderPath,
    std::vector<ModelPart*> const& parts,
    std::atomic_bool& logged
) {
    size_t headPartCount = 0;
    size_t suppressedHeadPartCount = 0;
    std::string headPartStates;
    for (ModelPart* part : parts) {
        if (part == nullptr) {
            continue;
        }
        std::string const& partName = part->mName.get().getString();
        if (!isHeadVisibilityPart(partName)) {
            continue;
        }
        ++headPartCount;
        bool const suppressed = !part->mVisible || part->mNeverRender;
        if (suppressed) {
            ++suppressedHeadPartCount;
        }
        if (!headPartStates.empty()) {
            headPartStates += ",";
        }
        headPartStates += partName;
        headPartStates += suppressed ? "[hidden]" : "[visible]";
        headPartStates += part->mNeverRender ? "[never-render]" : "[render-allowed]";
    }

    if (headPartCount == 0 || logged.exchange(true, std::memory_order_relaxed)) {
        return;
    }
    FirstPersonBodyMod::getInstance().getSelf().getLogger().info(
        "First-person {} path entered: head-parts={}, suppressed-head-parts={}, states={}.",
        renderPath,
        headPartCount,
        suppressedHeadPartCount,
        headPartStates
    );
}

void log3DSkinLayerSkinnedMeshGroups(Model* model) {
    if (model == nullptr || skinLayers3DSkinnedMeshGroupsLogged.load(std::memory_order_relaxed)) {
        return;
    }

    std::vector<std::shared_ptr<DataDrivenGeometry>> geometries;
    std::unordered_set<DataDrivenGeometry*> seenGeometries;
    auto addGeometry = [&](std::shared_ptr<DataDrivenGeometry> const& geometry) {
        if (geometry != nullptr && seenGeometries.insert(geometry.get()).second) {
            geometries.push_back(geometry);
        }
    };
    for (auto const& geometry : model->mGeometries.get()) {
        addGeometry(geometry);
    }
    for (auto const& [controller, _] : model->mRenderControllers.get()) {
        if (controller == nullptr) {
            continue;
        }
        for (auto const& geometry : controller->mReferencedGeometries.get()) {
            addGeometry(geometry);
        }
    }

    std::string report = "3D9 V2 skinned-mesh group map:";
    bool foundLayerGeometry = false;
    for (auto const& geometry : geometries) {
        auto const& geometryName = geometry->mGeoName.get().getString();
        if (geometryName.find("layer_3d") == std::string::npos) {
            continue;
        }
        foundLayerGeometry = true;
        size_t headGroupCount = 0;
        std::string groupStates;
        auto const& groups = geometry->mSkinnedMeshGroups.get();
        for (size_t groupIndex = 0; groupIndex < groups.size(); ++groupIndex) {
            SkinnedMeshGroup const& group = groups[groupIndex];
            std::unordered_set<ModelPart const*> groupParts;
            size_t headPartCount = 0;
            size_t otherPartCount = 0;
            std::string headPartNames;
            for (auto const& mesh : group.mSkinnedMeshes.get()) {
                if (mesh == nullptr) {
                    continue;
                }
                for (ModelPart* part : mesh->mSkinnedParts.get()) {
                    if (part == nullptr || !groupParts.insert(part).second) {
                        continue;
                    }
                    std::string const& partName = part->mName.get().getString();
                    if (isHeadVisibilityPart(partName)) {
                        ++headPartCount;
                        if (!headPartNames.empty()) {
                            headPartNames += ",";
                        }
                        headPartNames += partName;
                    } else {
                        ++otherPartCount;
                    }
                }
            }
            if (headPartCount == 0) {
                continue;
            }
            ++headGroupCount;
            if (!groupStates.empty()) {
                groupStates += " ";
            }
            groupStates += "[index=" + std::to_string(groupIndex);
            groupStates += ",id=" + std::to_string(group.mSkinnedMeshGroupIdentifier);
            groupStates += ",shouldDraw=" + std::to_string(group.mShouldDrawThisFrame ? 1 : 0);
            groupStates += ",meshes=" + std::to_string(group.mSkinnedMeshes.get().size());
            groupStates += ",headParts=" + std::to_string(headPartCount);
            groupStates += ",otherParts=" + std::to_string(otherPartCount);
            groupStates += ",names=" + headPartNames + "]";
        }
        report += " [geometry=" + geometryName;
        report += ",groups=" + std::to_string(groups.size());
        report += ",head-groups=" + std::to_string(headGroupCount);
        report += groupStates.empty() ? ",head-group-details=<none>]" : "," + groupStates + "]";
    }

    if (!foundLayerGeometry || skinLayers3DSkinnedMeshGroupsLogged.exchange(true, std::memory_order_relaxed)) {
        return;
    }
    FirstPersonBodyMod::getInstance().getSelf().getLogger().info(report);
}

void log3DSkinLayerGroupsAfterV2Frame(Model* model) {
    if (model == nullptr || skinLayers3DPostV2FrameGroupsLogged.load(std::memory_order_relaxed)) {
        return;
    }

    std::vector<std::shared_ptr<DataDrivenGeometry>> geometries;
    std::unordered_set<DataDrivenGeometry*> seenGeometries;
    auto addGeometry = [&](std::shared_ptr<DataDrivenGeometry> const& geometry) {
        if (geometry != nullptr && seenGeometries.insert(geometry.get()).second) {
            geometries.push_back(geometry);
        }
    };
    for (auto const& geometry : model->mGeometries.get()) {
        addGeometry(geometry);
    }
    for (auto const& [controller, _] : model->mRenderControllers.get()) {
        if (controller == nullptr) {
            continue;
        }
        for (auto const& geometry : controller->mReferencedGeometries.get()) {
            addGeometry(geometry);
        }
    }

    std::string report = "3D9 V2 post-generateFrame mesh-group draw flags:";
    bool foundLayerGeometry = false;
    for (auto const& geometry : geometries) {
        auto const& geometryName = geometry->mGeoName.get().getString();
        if (geometryName.find("layer_3d") == std::string::npos) {
            continue;
        }
        foundLayerGeometry = true;
        report += " [geometry=" + geometryName;
        auto const& groups = geometry->mSkinnedMeshGroups.get();
        report += ",groups=" + std::to_string(groups.size());
        for (size_t groupIndex = 0; groupIndex < groups.size(); ++groupIndex) {
            SkinnedMeshGroup const& group = groups[groupIndex];
            std::string headPartNames;
            size_t headPartCount = 0;
            std::unordered_set<ModelPart const*> groupParts;
            for (auto const& mesh : group.mSkinnedMeshes.get()) {
                if (mesh == nullptr) {
                    continue;
                }
                for (ModelPart* part : mesh->mSkinnedParts.get()) {
                    if (part == nullptr || !groupParts.insert(part).second) {
                        continue;
                    }
                    std::string const& partName = part->mName.get().getString();
                    if (!isHeadVisibilityPart(partName)) {
                        continue;
                    }
                    ++headPartCount;
                    if (!headPartNames.empty()) {
                        headPartNames += ",";
                    }
                    headPartNames += partName;
                }
            }
            report += " [index=" + std::to_string(groupIndex);
            report += ",id=" + std::to_string(group.mSkinnedMeshGroupIdentifier);
            report += ",shouldDraw=" + std::to_string(group.mShouldDrawThisFrame ? 1 : 0);
            report += ",meshes=" + std::to_string(group.mSkinnedMeshes.get().size());
            report += ",headParts=" + std::to_string(headPartCount);
            report += ",names=" + (headPartNames.empty() ? std::string("<none>") : headPartNames) + "]";
        }
        report += "]";
    }

    if (foundLayerGeometry && !skinLayers3DPostV2FrameGroupsLogged.exchange(true, std::memory_order_relaxed)) {
        FirstPersonBodyMod::getInstance().getSelf().getLogger().info(report);
    }
}

void logV2FrameRenderControllerEntries(DataDrivenRendererV2* renderer, Model* model) {
    if (renderer == nullptr || model == nullptr
        || skinLayers3DV2FrameControllerEntriesLogged.load(std::memory_order_relaxed)) {
        return;
    }

    auto const& frameScratch = renderer->mFrameScratch.get();
    if (frameScratch == nullptr) {
        return;
    }

    auto const& requestedEntries = frameScratch->mRenderEntries.get();
    auto const& actors = requestedEntries.mActorsToRender.get();
    auto const& renderParams = requestedEntries.mRenderParams.get();
    auto const& controllerEntries = frameScratch->mDataDrivenRendererData.get().mRenderControllers.get();
    auto const& controllerActors =
        frameScratch->mDataDrivenRendererData.get().mRenderControllerToActorIdx.get();
    auto* player = activeLocalPlayer.load(std::memory_order_relaxed);

    std::optional<uint> localActorIndex;
    for (size_t actorIndex = 0; actorIndex < actors.size(); ++actorIndex) {
        if (actors[actorIndex] == player) {
            localActorIndex = static_cast<uint>(actorIndex);
            break;
        }
    }
    if (!localActorIndex.has_value()) {
        for (size_t paramIndex = 0; paramIndex < renderParams.size(); ++paramIndex) {
            auto* params = renderParams[paramIndex];
            if (params != nullptr && params->mActor == player) {
                localActorIndex = static_cast<uint>(paramIndex);
                break;
            }
        }
    }

    std::string report = "3D9 V2 frame render-controller entries:";
    report += " actors=" + std::to_string(actors.size());
    report += ",renderParams=" + std::to_string(renderParams.size());
    report += ",controllerEntries=" + std::to_string(controllerEntries.size());
    report += ",controllerActorMap=" + std::to_string(controllerActors.size());
    report += ",localActorIndex=";
    report += localActorIndex.has_value() ? std::to_string(*localActorIndex) : "<not-found>";

    if (localActorIndex.has_value()) {
        size_t entryCount = std::min(controllerEntries.size(), controllerActors.size());
        for (size_t entryIndex = 0; entryIndex < entryCount; ++entryIndex) {
            uint const actorIndex = type_safe::get(controllerActors[entryIndex]);
            if (actorIndex != *localActorIndex) {
                continue;
            }
            auto const& entry = controllerEntries[entryIndex];
            uint const controllerIndex = entry.mRenderControllerIdx;
            report += " [entry=" + std::to_string(entryIndex);
            report += ",controllerIndex=" + std::to_string(controllerIndex);
            report += ",subLayer=" + std::to_string(entry.mSubRenderLayerIndex);
            report += ",count=" + std::to_string(entry.mCount);
            if (controllerIndex < model->mRenderControllers.get().size()) {
                auto const& [controller, enabledExpression] = model->mRenderControllers.get()[controllerIndex];
                report += ",modelControllerAtIndex=";
                report += controller == nullptr ? "<null>" : controller->mName.get().getString();
                if (controller != nullptr) {
                    for (auto const& geometry : controller->mReferencedGeometries.get()) {
                        if (geometry != nullptr) {
                            report += ",geometry=" + geometry->mGeoName.get().getString();
                        }
                    }
                }
                auto const* enabledValue = std::get_if<float>(&enabledExpression.mImpl.get());
                if (enabledValue != nullptr) {
                    report += ",enabled=" + std::to_string(*enabledValue);
                }
            } else {
                report += ",modelController=<index-out-of-range>";
            }
            report += "]";
        }
    }

    if (!skinLayers3DV2FrameControllerEntriesLogged.exchange(true, std::memory_order_relaxed)) {
        FirstPersonBodyMod::getInstance().getSelf().getLogger().info(report);
    }
}

void register3DSkinLayerSkinnedMeshGroups(Model* model) {
    if (model == nullptr) {
        return;
    }

    std::lock_guard lock(skinLayerMeshDrawInfoMutex);
    if (registeredSkinLayerGroupModel == model) {
        return;
    }

    registeredSkinLayerGroupModel = model;
    skinLayerMeshDrawInfo.clear();
    loggedSkinLayerMeshDraws.clear();
    firstUnregisteredSkinLayerMeshDrawAfterRegistrationLogged.store(false, std::memory_order_relaxed);

    std::vector<std::shared_ptr<DataDrivenGeometry>> geometries;
    std::unordered_set<DataDrivenGeometry*> seenGeometries;
    auto addGeometry = [&](std::shared_ptr<DataDrivenGeometry> const& geometry) {
        if (geometry != nullptr && seenGeometries.insert(geometry.get()).second) {
            geometries.push_back(geometry);
        }
    };
    for (auto const& geometry : model->mGeometries.get()) {
        addGeometry(geometry);
    }
    for (auto const& [controller, _] : model->mRenderControllers.get()) {
        if (controller == nullptr) {
            continue;
        }
        for (auto const& geometry : controller->mReferencedGeometries.get()) {
            addGeometry(geometry);
        }
    }

    for (auto const& geometry : geometries) {
        auto const& geometryName = geometry->mGeoName.get().getString();
        if (geometryName.find("layer_3d") == std::string::npos) {
            continue;
        }
        auto const& groups = geometry->mSkinnedMeshGroups.get();
        for (size_t groupIndex = 0; groupIndex < groups.size(); ++groupIndex) {
            SkinnedMeshGroup const& group = groups[groupIndex];
            auto const& meshes = group.mSkinnedMeshes.get();
            for (size_t meshIndex = 0; meshIndex < meshes.size(); ++meshIndex) {
                auto const& mesh = meshes[meshIndex];
                if (mesh == nullptr) {
                    continue;
                }
                SkinLayerMeshDrawInfo info{
                    .geometryName = geometryName,
                    .groupIndex = groupIndex,
                    .meshIndex = meshIndex,
                };
                std::unordered_set<ModelPart const*> meshParts;
                for (ModelPart* part : mesh->mSkinnedParts.get()) {
                    if (part == nullptr || !meshParts.insert(part).second) {
                        continue;
                    }
                    std::string const& partName = part->mName.get().getString();
                    if (isHeadVisibilityPart(partName)) {
                        ++info.headPartCount;
                        if (!info.headPartNames.empty()) {
                            info.headPartNames += ",";
                        }
                        info.headPartNames += partName;
                    } else {
                        ++info.otherPartCount;
                    }
                }
                skinLayerMeshDrawInfo.emplace(mesh.get(), std::move(info));
            }
        }
    }
    FirstPersonBodyMod::getInstance().getSelf().getLogger().info(
        "Registered local 3D9 layer mesh pointers for draw tracing: {}.",
        skinLayerMeshDrawInfo.size()
    );
}

std::vector<ModelPart*> const& headModelParts(Model* model);
void suppressHeadInFirstPersonPartVisibility(
    ModelPart*                               part,
    std::vector<HiddenVisibilityRuleState>& hiddenRules
);

void overrideControllerVisibility(
    std::shared_ptr<RenderController> const& controller,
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
    state.controller = controller;
    state.expression = &expression;
    state.original = std::move(expressionImpl);
    expressionImpl = value;
    controller->mShouldRebuildAnimationMatrices = true;
}

void suppressControllerVisibility(
    std::shared_ptr<RenderController> const& controller,
    ExpressionNode& expression,
    ControllerVisibilityStateSet& stateSet
) {
    overrideControllerVisibility(controller, expression, stateSet, 0.0F);
}

void enable3DSkinLayersInFirstPerson(Model* model, ControllerVisibilityStateSet& stateSet) {
    if (model == nullptr) {
        return;
    }

    auto& renderControllers = model->mRenderControllers.get();
    bool hasFirstPersonLayer = false;
    bool hasThirdPersonLayer = false;
    bool hasHeadlessFirstPersonLayer = false;
    for (auto const& [controller, _] : renderControllers) {
        if (controller == nullptr) {
            continue;
        }
        auto const& name = controller->mName.get().getString();
        hasFirstPersonLayer |= name == "controller.render.pandamine5.first_person_layer";
        hasThirdPersonLayer |= name == "controller.render.pandamine5.third_person_layer";
        hasHeadlessFirstPersonLayer |= name == "controller.render.bfp.first_person_headless";
    }
    if (!hasFirstPersonLayer || !hasThirdPersonLayer) {
        return;
    }

    for (auto& [controller, enabled] : renderControllers) {
        if (controller == nullptr) {
            continue;
        }
        auto const& name = controller->mName.get().getString();
        if (name == "controller.render.pandamine5.first_person_layer") {
            suppressControllerVisibility(controller, enabled, stateSet);
        } else if (name == "controller.render.pandamine5.third_person_layer") {
            overrideControllerVisibility(controller, enabled, stateSet, hasHeadlessFirstPersonLayer ? 0.0F : 1.0F);
        } else if (name == "controller.render.bfp.first_person_headless") {
            overrideControllerVisibility(controller, enabled, stateSet, 1.0F);
        } else if (name == "controller.render.player.first_person") {
            for (auto& [partName, expression] : controller->mPartVisibility.get()) {
                if (partName == "*Sleeve" || partName == "jacket" || partName == "*Pants") {
                    suppressControllerVisibility(controller, expression, stateSet);
                }
            }
        }
    }
    if (!skinLayers3DCompatibilityLogged.exchange(true, std::memory_order_relaxed)) {
        FirstPersonBodyMod::getInstance().getSelf().getLogger().info(
            "3D9 Skin Layer first-person compatibility is active."
        );
    }
    if (hasHeadlessFirstPersonLayer
        && !skinLayers3DHeadlessControllerLogged.exchange(true, std::memory_order_relaxed)) {
        FirstPersonBodyMod::getInstance().getSelf().getLogger().info(
            "3D9 first-person headless geometry controller is active."
        );
    }
    if (!skinLayers3DGeometryDiagnosticLogged.exchange(true, std::memory_order_relaxed)) {
        std::string report = "3D9 first-person runtime geometry:";
        size_t modelHatPartCount = 0;
        for (ModelPart* part : headModelParts(model)) {
            auto const& partName = part->mName.get().getString();
            if (partName == "hat" || partName.rfind("hat_", 0) == 0) {
                ++modelHatPartCount;
            }
        }
        report += " model-hat-parts=";
        report += std::to_string(modelHatPartCount);
        for (auto const& [controller, enabled] : renderControllers) {
            if (controller == nullptr) {
                continue;
            }
            auto const& name = controller->mName.get().getString();
            if (name != "controller.render.pandamine5.third_person_layer"
                && name != "controller.render.bfp.first_person_headless") {
                continue;
            }
            auto const* enabledValue = std::get_if<float>(&enabled.mImpl.get());
            report += " [";
            report += name;
            report += " enabled=";
            report += enabledValue == nullptr ? "expression" : std::to_string(*enabledValue);
            for (auto const& geometry : controller->mReferencedGeometries.get()) {
                if (geometry == nullptr) {
                    continue;
                }
                size_t hatBoneCount = 0;
                for (auto const& part : geometry->mModelParts.get()) {
                    auto const& partName = part.mName.get().getString();
                    if (partName == "hat" || partName.rfind("hat_", 0) == 0) {
                        ++hatBoneCount;
                    }
                }
                report += " geometry=";
                report += geometry->mGeoName.get().getString();
                report += " hat-bones=";
                report += std::to_string(hatBoneCount);
            }
            report += "]";
        }
        FirstPersonBodyMod::getInstance().getSelf().getLogger().info(report);
    }
}

void suppressModelControllerVisibility(Model* model, ControllerVisibilityStateSet& stateSet) {
    if (model == nullptr) {
        return;
    }
    enable3DSkinLayersInFirstPerson(model, stateSet);
    for (auto const& [controller, _] : model->mRenderControllers.get()) {
        if (controller == nullptr) {
            continue;
        }
        bool is3D9ThirdPersonLayer =
            controller->mName.get().getString() == "controller.render.pandamine5.third_person_layer";
        for (auto& [partName, expression] : controller->mPartVisibility.get()) {
            if (isHeadVisibilityPart(partName) || (is3D9ThirdPersonLayer && partName != "*")) {
                suppressControllerVisibility(controller, expression, stateSet);
            }
        }
    }
}

void restoreControllerVisibility(ControllerVisibilityStateSet& stateSet) {
    while (!stateSet.states.empty()) {
        auto& state = stateSet.states.back();
        state.expression->mImpl.get() = std::move(state.original);
        state.controller->mShouldRebuildAnimationMatrices = true;
        stateSet.states.pop_back();
    }
}

std::vector<ModelPart*> const& headModelParts(Model* model) {
    struct Cache {
        Model*             model = nullptr;
        void const*        allPartsData = nullptr;
        void const*        geometriesData = nullptr;
        void const*        renderControllersData = nullptr;
        size_t             partCount = 0;
        std::uintptr_t     referencedGeometrySignature = 0;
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
    auto const& renderControllers = model->mRenderControllers.get();
    size_t partCount = allParts.size();
    for (auto const& geometry : geometries) {
        if (geometry != nullptr) {
            partCount += geometry->mModelParts.get().size();
        }
    }
    std::uintptr_t referencedGeometrySignature = 1469598103934665603ULL;
    for (auto const& [controller, _] : renderControllers) {
        if (controller == nullptr) {
            continue;
        }
        auto const& referencedGeometries = controller->mReferencedGeometries.get();
        referencedGeometrySignature =
            (referencedGeometrySignature * 1099511628211ULL)
            ^ reinterpret_cast<std::uintptr_t>(controller.get());
        referencedGeometrySignature =
            (referencedGeometrySignature * 1099511628211ULL)
            ^ reinterpret_cast<std::uintptr_t>(referencedGeometries.data());
        for (auto const& geometry : referencedGeometries) {
            if (geometry != nullptr) {
                partCount += geometry->mModelParts.get().size();
                referencedGeometrySignature =
                    (referencedGeometrySignature * 1099511628211ULL)
                    ^ reinterpret_cast<std::uintptr_t>(geometry.get());
            }
        }
    }
    if (cache.model == model && cache.allPartsData == allParts.data()
        && cache.geometriesData == geometries.data()
        && cache.renderControllersData == renderControllers.data()
        && cache.partCount == partCount
        && cache.referencedGeometrySignature == referencedGeometrySignature) {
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
    for (auto const& [controller, _] : renderControllers) {
        if (controller == nullptr) {
            continue;
        }
        for (auto const& geometry : controller->mReferencedGeometries.get()) {
            if (geometry == nullptr) {
                continue;
            }
            for (ModelPart& part : geometry->mModelParts.get()) {
                addHeadRoot(&part);
            }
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
    cache.renderControllersData = renderControllers.data();
    cache.partCount = partCount;
    cache.referencedGeometrySignature = referencedGeometrySignature;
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
    for (auto const& state : hiddenV2VisibilityRules) {
        std::get<float>(state.expression->mImpl.get()) = state.originalValue;
    }
    hiddenV2VisibilityRules.clear();
    restoreControllerVisibility(hiddenV2ControllerVisibility);
    restoreHiddenV2HeadBones();
}

bool restoreV2HeadForUi() {
    if (hiddenV2Renderer == nullptr
        || (hiddenV2Parts.empty() && hiddenV2VisibilityRules.empty()
            && hiddenV2ControllerVisibility.states.empty() && hiddenV2BoneMatrices.empty())) {
        return false;
    }

    for (auto const& state : hiddenV2Parts) {
        state.part->mVisible = state.wasVisible;
        state.part->mNeverRender = state.wasNeverRender;
    }
    for (auto const& state : hiddenV2VisibilityRules) {
        std::get<float>(state.expression->mImpl.get()) = state.originalValue;
    }
    hiddenV2VisibilityRules.clear();
    restoreControllerVisibility(hiddenV2ControllerVisibility);
    restoreHiddenV2HeadBones();
    return true;
}

void reapplyV2HeadAfterUi(LocalPlayer* player) {
    for (auto const& state : hiddenV2Parts) {
        state.part->mVisible = false;
        state.part->mNeverRender = true;
        suppressHeadInFirstPersonPartVisibility(state.part, hiddenV2VisibilityRules);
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
        suppressHeadInFirstPersonPartVisibility(part, hiddenV2VisibilityRules);
    }
}

void suppressHeadInFirstPersonPartVisibility(
    ModelPart*                               part,
    std::vector<HiddenVisibilityRuleState>& hiddenRules
) {
    if (part == nullptr) {
        return;
    }

    for (auto&& [controller, expression] : part->mIsVisibleMap.get()) {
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
        logHeadPartSuppressionState("legacy DataDrivenRenderer", headParts, skinLayers3DLegacyRenderTraceLogged);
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
    if (player != nullptr && &actor == player) {
        setFirstPersonMolangVariable(actor, suppressHead);
    }
    if (suppressHead) {
        auto* localPlayer = static_cast<Player*>(player);
        suppressAnimationHeadBones(actor.mAnimationComponent.get());
        suppressAnimationHeadBones(localPlayer->mFirstPersonAnimationComponent.get());
        suppressV2ModelHead(renderer);
        Model* const model = renderer == nullptr ? nullptr : renderer->mModel.get();
        register3DSkinLayerSkinnedMeshGroups(model);
        logHeadPartSuppressionState("V2 actor-submit", headModelParts(model), skinLayers3DV2RenderTraceLogged);
        log3DSkinLayerSkinnedMeshGroups(model);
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
    Model* const model = hiddenV2Renderer == nullptr ? nullptr : hiddenV2Renderer->mModel.get();
    logV2FrameRenderControllerEntries(this, model);
    log3DSkinLayerGroupsAfterV2Frame(model);
    restoreHiddenV2Parts();
    restoreHiddenV2HeadBones();
    return result;
}

LL_TYPE_INSTANCE_HOOK(
    SkinLayerSkinnedMeshDrawHook,
    ll::memory::HookPriority::Low,
    SkinnedMesh,
    &SkinnedMesh::draw,
    void,
    ScreenContext&                          screenContext,
    dragon::RenderMetadata const&           renderMetadata,
    RenderController const*                 renderController,
    uint                                    subRenderLayerIndex,
    MaterialVariants const&                 materialVariants,
    ClientPBRTextureData const&             textureData,
    SortedMeshDrawList*                     sortedMeshDrawList,
    std::optional<glm::mat4x4> const&       previousActorTransform,
    std::optional<MERSUniformData> const&   mersUniforms,
    ShadowContext                           shadowContext,
    bool                                    isDitheringEnabled
) {
    std::optional<SkinLayerMeshDrawInfo> drawInfo;
    bool shouldDraw = mShouldDrawThisFrame;
    size_t registeredMeshCount = 0;
    {
        std::lock_guard lock(skinLayerMeshDrawInfoMutex);
        registeredMeshCount = skinLayerMeshDrawInfo.size();
        auto const found = skinLayerMeshDrawInfo.find(this);
        if (found != skinLayerMeshDrawInfo.end() && loggedSkinLayerMeshDraws.insert(this).second) {
            drawInfo = found->second;
        }
    }
    std::string const controllerName =
        renderController == nullptr ? "<null>" : renderController->mName.get().getString();
    if (drawInfo.has_value()) {
        FirstPersonBodyMod::getInstance().getSelf().getLogger().info(
            "3D9 skinned-mesh draw observed: geometry={}, group={}, mesh={}, controller={}, shouldDraw={}, "
            "headParts={}, otherParts={}, names={}.",
            drawInfo->geometryName,
            drawInfo->groupIndex,
            drawInfo->meshIndex,
            controllerName,
            shouldDraw ? 1 : 0,
            drawInfo->headPartCount,
            drawInfo->otherPartCount,
            drawInfo->headPartNames.empty() ? "<none>" : drawInfo->headPartNames
        );
    } else if (registeredMeshCount != 0
               && !firstUnregisteredSkinLayerMeshDrawAfterRegistrationLogged.exchange(
                   true,
                   std::memory_order_relaxed
               )) {
        FirstPersonBodyMod::getInstance().getSelf().getLogger().info(
            "Skinned-mesh draw after local 3D9 registration did not match a registered mesh: "
            "controller={}, shouldDraw={}, parts={}, registeredMeshes={}.",
            controllerName,
            shouldDraw ? 1 : 0,
            mSkinnedParts.get().size(),
            registeredMeshCount
        );
    }
    origin(
        screenContext,
        renderMetadata,
        renderController,
        subRenderLayerIndex,
        materialVariants,
        textureData,
        sortedMeshDrawList,
        previousActorTransform,
        mersUniforms,
        shadowContext,
        isDitheringEnabled
    );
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
    if (std::isfinite(directionLength) && directionLength > 0.001F) {
        rayDirection /= directionLength;
    }
    constexpr float maxCameraTargetReach = 5.0F;
    float range = std::min(isPicking ? system->mPickRange : system->mInteractRange, maxCameraTargetReach);
    glm::vec3 const cameraToPlayerOrigin{
        expectedRayOrigin.x - vanillaCameraOrigin.x,
        expectedRayOrigin.y - vanillaCameraOrigin.y,
        expectedRayOrigin.z - vanillaCameraOrigin.z
    };
    float const projection = glm::dot(cameraToPlayerOrigin, rayDirection);
    float const discriminant = projection * projection + range * range
        - glm::dot(cameraToPlayerOrigin, cameraToPlayerOrigin);
    if (discriminant <= 0.0F) {
        range = 0.0F;
    } else {
        range = -projection + std::sqrt(discriminant);
    }
    if (cameraState.forwardValid && blockSource != nullptr
        && std::isfinite(directionLength) && directionLength > 0.001F
        && std::isfinite(range) && range > 0.0F) {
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
        } else {
            publishCameraPlacementTarget(cameraHit, *blockSource);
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
        lockCameraPickTarget(*cameraTarget);
        return origin(cameraTarget->block, cameraTarget->face, hasDestroyedBlock);
    }
    if (isCameraOffsetTargetingActive()) {
        hasDestroyedBlock = false;
        return false;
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
        lockCameraPickTarget(*cameraTarget);
        return origin(cameraTarget->block, cameraTarget->face, hasDestroyedBlock);
    }
    if (isCameraOffsetTargetingActive()) {
        hasDestroyedBlock = false;
        return false;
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
        return origin(cameraTarget->block, cameraTarget->face, playerPos, hasDestroyedBlock);
    }
    if (isCameraOffsetTargetingActive()) {
        hasDestroyedBlock = false;
        return false;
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
        clearLockedCameraPickTarget();
        return;
    }
    if (isCameraOffsetTargetingActive()) {
        clearLockedCameraPickTarget();
        return;
    }
    origin(pos);
    clearLockedCameraPickTarget();
}

Vec3 getCameraPlacementLocalHit(CameraPlacementTarget const& cameraTarget) {
    return {
        cameraTarget.hit.x - static_cast<float>(cameraTarget.block.x),
        cameraTarget.hit.y - static_cast<float>(cameraTarget.block.y),
        cameraTarget.hit.z - static_cast<float>(cameraTarget.block.z)
    };
}

char const* getVanillaPlacementRoute(
    BlockPos const& inputBlock,
    uchar inputFace,
    CameraPlacementTarget const& cameraTarget
) {
    constexpr uchar topFace = static_cast<uchar>(FacingID::Up);
    constexpr uchar bottomFace = static_cast<uchar>(FacingID::Down);
    bool const targetsSameBlock = inputBlock.x == cameraTarget.block.x
        && inputBlock.y == cameraTarget.block.y
        && inputBlock.z == cameraTarget.block.z;
    if (inputFace == topFace && cameraTarget.face != topFace && !targetsSameBlock) {
        return "vanilla-top-face";
    }
    if (inputFace != topFace && inputFace != bottomFace && cameraTarget.face == bottomFace) {
        return "vanilla-side-face";
    }
    return nullptr;
}

bool placementTargetMatches(
    BlockPos const& inputBlock,
    uchar inputFace,
    CameraPlacementTarget const& cameraTarget
) {
    return inputBlock.x == cameraTarget.block.x
        && inputBlock.y == cameraTarget.block.y
        && inputBlock.z == cameraTarget.block.z
        && inputFace == cameraTarget.face;
}

LL_TYPE_INSTANCE_HOOK(
    GameModeCameraOffsetUseItemOnHook,
    ll::memory::HookPriority::High,
    GameMode,
    &GameMode::$useItemOn,
    InteractionResult,
    ItemStack& item,
    BlockPos const& at,
    uchar face,
    Vec3 const& hit,
    HandSlot handSlot,
    Block const* targetBlock,
    bool isFirstEvent
) {
    auto const cameraTarget = getLatestCameraPlacementTarget();
    if (!cameraTarget || cameraTarget->targetBlock == nullptr) {
        recordCameraPlacementPacketDecision(at, face, std::nullopt);
        return origin(item, at, face, hit, handSlot, targetBlock, isFirstEvent);
    }

    char const* const vanillaRoute = getVanillaPlacementRoute(at, face, *cameraTarget);
    bool const targetMatches = placementTargetMatches(at, face, *cameraTarget);
    if (vanillaRoute != nullptr || targetMatches) {
        recordCameraPlacementPacketDecision(at, face, std::nullopt);
        return origin(item, at, face, hit, handSlot, targetBlock, isFirstEvent);
    }

    recordCameraPlacementPacketDecision(at, face, cameraTarget);
    Vec3 const selectedHit = cameraTarget->hit;
    InteractionResult result = origin(
        item,
        cameraTarget->block,
        cameraTarget->face,
        selectedHit,
        handSlot,
        cameraTarget->targetBlock,
        isFirstEvent
    );
    if (!result.mSuccess) {
        recordCameraPlacementPacketDecision(at, face, std::nullopt);
        result = origin(item, at, face, hit, handSlot, targetBlock, isFirstEvent);
    }
    return result;
}

LL_TYPE_INSTANCE_HOOK(
    SurvivalModeCameraOffsetUseItemOnHook,
    ll::memory::HookPriority::High,
    SurvivalMode,
    &SurvivalMode::$useItemOn,
    InteractionResult,
    ItemStack& item,
    BlockPos const& at,
    uchar face,
    Vec3 const& hit,
    HandSlot handSlot,
    Block const* targetBlock,
    bool isFirstEvent
) {
    auto const cameraTarget = getLatestCameraPlacementTarget();
    if (!cameraTarget || cameraTarget->targetBlock == nullptr) {
        recordCameraPlacementPacketDecision(at, face, std::nullopt);
        return origin(item, at, face, hit, handSlot, targetBlock, isFirstEvent);
    }

    char const* const vanillaRoute = getVanillaPlacementRoute(at, face, *cameraTarget);
    bool const targetMatches = placementTargetMatches(at, face, *cameraTarget);
    if (vanillaRoute != nullptr || targetMatches) {
        recordCameraPlacementPacketDecision(at, face, std::nullopt);
        return origin(item, at, face, hit, handSlot, targetBlock, isFirstEvent);
    }

    recordCameraPlacementPacketDecision(at, face, cameraTarget);
    Vec3 const selectedHit = cameraTarget->hit;
    InteractionResult result = origin(
        item,
        cameraTarget->block,
        cameraTarget->face,
        selectedHit,
        handSlot,
        cameraTarget->targetBlock,
        isFirstEvent
    );
    if (!result.mSuccess) {
        recordCameraPlacementPacketDecision(at, face, std::nullopt);
        result = origin(item, at, face, hit, handSlot, targetBlock, isFirstEvent);
    }
    return result;
}

LL_TYPE_INSTANCE_HOOK(
    CameraOffsetPlacementTransactionHook,
    ll::memory::HookPriority::Low,
    LoopbackPacketSender,
    &LoopbackPacketSender::$send,
    void,
    Packet& packet
) {
    if (packet.getId() == MinecraftPacketIds::InventoryTransaction) {
        auto& transactionPacket = static_cast<InventoryTransactionPacket&>(packet);
        auto* const transaction = transactionPacket.mTransaction.get();
        if (transaction != nullptr && transaction->mType == ComplexInventoryTransaction::Type::ItemUseTransaction) {
            auto& itemUse = static_cast<ItemUseInventoryTransaction&>(*transaction);
            if (itemUse.mActionType == ItemUseInventoryTransaction::ActionType::Place) {
                BlockPos const inputBlock = itemUse.mPos.get();
                uchar const inputFace = itemUse.mFace;
                auto const decision = consumeCameraPlacementPacketDecision(inputBlock, inputFace);
                if (decision && decision->cameraTarget && decision->cameraTarget->targetBlock != nullptr) {
                    CameraPlacementTarget const& cameraTarget = *decision->cameraTarget;
                    itemUse.mPos.get() = cameraTarget.block;
                    itemUse.mFace = cameraTarget.face;
                    itemUse.mClickPos.get() = getCameraPlacementLocalHit(cameraTarget);
                    itemUse.mTargetBlockId = cameraTarget.targetBlock->mNetworkId;
                }
            }
        }
    }
    origin(packet);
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

bool installCameraPlacementHooks() {
    if (cameraPlacementHooksInstalled) {
        return true;
    }

    if (GameModeCameraOffsetUseItemOnHook::hook() != 0) {
        FirstPersonBodyMod::getInstance().getSelf().getLogger().error(
            "Could not install the GameMode block-placement target hook."
        );
        return false;
    }
    if (SurvivalModeCameraOffsetUseItemOnHook::hook() != 0) {
        FirstPersonBodyMod::getInstance().getSelf().getLogger().error(
            "Could not install the SurvivalMode block-placement target hook."
        );
        if (!GameModeCameraOffsetUseItemOnHook::unhook()) {
            FirstPersonBodyMod::getInstance().getSelf().getLogger().error(
                "Could not roll back the GameMode block-placement target hook."
            );
        }
        return false;
    }

    if (CameraOffsetPlacementTransactionHook::hook() == 0) {
        cameraPlacementTransactionHookInstalled = true;
    } else {
        FirstPersonBodyMod::getInstance().getSelf().getLogger().error(
            "Could not install the placement transaction synchronization hook."
        );
    }

    cameraPlacementHooksInstalled = true;
    FirstPersonBodyMod::getInstance().getSelf().getLogger().info(
        "Camera-offset block-placement hooks installed."
    );
    return true;
}

bool removeCameraPlacementHooks() {
    if (!cameraPlacementHooksInstalled && !cameraPlacementTransactionHookInstalled) {
        return true;
    }

    bool const survivalRemoved = !cameraPlacementHooksInstalled || SurvivalModeCameraOffsetUseItemOnHook::unhook();
    bool const gameModeRemoved = !cameraPlacementHooksInstalled || GameModeCameraOffsetUseItemOnHook::unhook();
    bool const transactionRemoved = !cameraPlacementTransactionHookInstalled
        || CameraOffsetPlacementTransactionHook::unhook();
    bool const removed = survivalRemoved && gameModeRemoved && transactionRemoved;
    if (survivalRemoved && gameModeRemoved) {
        cameraPlacementHooksInstalled = false;
    }
    if (transactionRemoved) {
        cameraPlacementTransactionHookInstalled = false;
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
    if (player != nullptr) {
        setFirstPersonMolangVariable(*player, enabled.load(std::memory_order_relaxed) && isFirstPerson);
    }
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
        if (version < 14) {
            positions = data.find("cameraPositions");
            std::size_t const lookingDownIndex = static_cast<std::size_t>(CameraMode::LookingDown);
            if (positions != data.end() && positions->is_array() && lookingDownIndex < positions->size()
                && (*positions)[lookingDownIndex].is_object()) {
                auto& lookingDown = (*positions)[lookingDownIndex];
                if (std::abs(lookingDown.value("vertical", config.cameraPositions[lookingDownIndex].vertical) - 0.1F)
                    <= 0.0001F) {
                    lookingDown["vertical"] = config.cameraPositions[lookingDownIndex].vertical;
                }
            }
        }
        data.erase("cameraBasePositions");
        data.erase("cameraCollision");
        return ll::config::defaultConfigUpdater(config, data);
    };
    bool needsSave = !ll::config::loadConfig(mConfig, sourceConfigPath, migrateConfig);
    needsSave = needsSave || migrateLegacyConfig;

    needsSave = needsSave || mConfig.version != 14;
    mConfig.version = 14;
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
    if (mEnabled) {
        patchActionsAndStuffPlayerEntity();
    }
    return true;
}

FirstPersonBodyConfig FirstPersonBodyMod::getSettings() const {
    std::lock_guard lock(mConfigMutex);
    return mConfig;
}

void FirstPersonBodyMod::updateSettings(FirstPersonBodyConfig settings, bool persist) {
    settings.version = 14;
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
    if (SkinLayerSkinnedMeshDrawHook::hook() != 0) {
        getSelf().getLogger().error(
            "Could not install the 3D9 skinned-mesh draw diagnostic; mesh draw calls will not be traced."
        );
    } else {
        skinLayerMeshDrawHookInstalled = true;
        getSelf().getLogger().info("3D9 skinned-mesh draw diagnostic installed.");
    }
    if (!installCameraInteractionHooks()) {
        getSelf().getLogger().error(
            "Camera-offset split-control block interactions will remain vanilla."
        );
    }
    if (!installCameraPlacementHooks()) {
        getSelf().getLogger().error(
            "Camera-offset block placement will remain vanilla."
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
        bool cameraPlacementHooksRemoved = removeCameraPlacementHooks();
        bool cameraSelectionRenderHooksRemoved = removeCameraSelectionRenderHooks();
        bool cameraHookRemoved = FirstPersonViewHook::unhook();
        bool itemHookRemoved = VanillaFirstPersonItemsHook::unhook();
        bool ditheringHookRemoved = FirstPersonDitheringHook::unhook();
        bool legacyHeadHookRemoved = HideFirstPersonHeadHook::unhook();
        bool v2HeadHookRemoved = DataDrivenRendererV2ActorSubmitHook::unhook();
        bool v2FrameHookRemoved = DataDrivenRendererV2FrameHook::unhook();
        bool skinLayerMeshDrawHookRemoved = !skinLayerMeshDrawHookInstalled
            || SkinLayerSkinnedMeshDrawHook::unhook();
        if (skinLayerMeshDrawHookRemoved) {
            skinLayerMeshDrawHookInstalled = false;
        }
        if (!hitDetectHookRemoved || !cameraInteractionHooksRemoved || !cameraPlacementHooksRemoved
            || !cameraSelectionRenderHooksRemoved
            || !cameraHookRemoved
            || !itemHookRemoved || !ditheringHookRemoved
            || !legacyHeadHookRemoved || !v2HeadHookRemoved || !v2FrameHookRemoved
            || !skinLayerMeshDrawHookRemoved) {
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
