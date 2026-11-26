// Port of BetterVR's WeaponMotionAnalyser (reference/BotW-BetterVR/src/game/botw/player/weapon_motion.cpp/.h):
// decides from the weapon hand's motion whether a slash or a stab is under way. Same signals, thresholds
// (profile SWING_NORMAL, BetterVR's default) and state machine; only glm is replaced by the small helpers here
// and the debug snapshot / sample history (BetterVR's debug overlay) are left out.
// Input: the grip pose and its linear / angular velocity in the tracking space (BetterVR: inputs.shared
// poseLocation / poseVelocity), the head position, and the sample time in nanoseconds.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace totkvr {

struct SwingVec { float x = 0, y = 0, z = 0; };
struct SwingQuat { float x = 0, y = 0, z = 0, w = 1; };

class WeaponMotionAnalyser {
public:
    enum class AttackType { None = 0, Slash = 1, Stab = 2 };
    static constexpr float HAND_VELOCITY_LENGTH_THRESHOLD = 2.0f;

    bool IsAttacking() const { return attack_active_; }
    float GetSwingPower() const { return swing_power_; }
    float GetHandSpeed() const { return hand_speed_; }
    AttackType LockedType() const { return locked_; }

    void Update(const SwingVec& position, const SwingQuat& rotation, const SwingVec& linear_velocity,
                const SwingVec& angular_velocity, bool tracked, const SwingVec& head_position, int64_t time_ns) {
        const float dt = prev_time_ > 0 ? static_cast<float>(time_ns - prev_time_) / 1e9f : 0.0f;
        if (!tracked) {
            ComputeLocalSignals(linear_velocity, angular_velocity, rotation, dt);
            prev_ang_vel_ = angular_velocity;
            prev_local_lin_vel_ = local_lin_vel_;
            prev_time_ = time_ns;
            return;
        }
        ComputeLocalSignals(linear_velocity, angular_velocity, rotation, dt);
        angular_drift_ = ComputeAngularDrift(angular_velocity, dt);
        ComputeSmoothedSignals(dt);
        if (dt > 0.0f) {
            smoothed_frame_dt_ = smoothed_frame_dt_ == 0.0f ? dt : Lerp(smoothed_frame_dt_, dt, 1.0f - std::exp(-dt / 0.5f));
        }
        const float hand_to_head = Len(Sub(position, head_position));
        if (hand_to_head <= 1.2f) UpdateArmCalibration(hand_to_head);
        const float dt_accum = std::min(dt, 0.05f);
        DetectAttackType(position, rotation, time_ns, dt_accum);
        CheckAttackSteadiness(time_ns, dt_accum);
        UpdateAttackActivity(rotation, position);
        UpdateSwingPower();
        prev_ang_vel_ = angular_velocity;
        prev_local_lin_vel_ = local_lin_vel_;
        prev_time_ = time_ns;
    }

    void Reset() {
        bad_accum_ = 0.0f;
        attack_active_ = false;
        swing_power_ = 0.0f;
        peak_velocity_ = 0.0f;
        smoothed_lin_accel_ = {};
        smoothed_lin_accel_slow_ = {};
        smoothed_flat_ang_acc_ = 0.0f;
        smoothed_ang_drift_ = 0.0f;
        lock_time_ = 0;
        prev_local_lin_vel_ = {};
        prev_flat_ang_vel_ = {};
        prev_ang_vel_ = {};
        prev_time_ = 0;
        good_swing_accum_ = 0.0f;
        last_good_swing_ = 0;
        good_stab_accum_ = 0.0f;
        last_good_stab_ = 0;
        locked_ = AttackType::None;
    }

private:
    // WeaponProfile::ForSensitivity(SWING_NORMAL)
    static constexpr float kStabSpeedThreshold = 0.05f;
    static constexpr float kStabAccThreshold = 4.0f;
    static constexpr float kStabLinearSteadiness = 0.70710678f; // cos(pi / 4)
    static constexpr float kStabAngularSteadiness = 4.5f;
    static constexpr float kStabTravelDistance = 0.12f;
    static constexpr float kStabAccSmoothing = 0.050f;
    static constexpr float kStabVelocityThreshold = 1.0f;
    static constexpr float kSlashSpeedThreshold = 1.5f;
    static constexpr float kSlashAccThreshold = 20.0f;
    static constexpr float kSlashVelocityThreshold = 7.0f;
    static constexpr float kSlashAccDriftThreshold = 10.0f;
    static constexpr float kSlashTravelAngle = 3.14159265f / 5.0f; // 36 degrees
    static constexpr float kMaxBadDuration = 0.022f;
    static constexpr int64_t kGoodSampleGrace = 40000000; // 40 ms
    static constexpr float kMinGoodSwingDuration = 0.040f;
    static constexpr float kMinGoodStabDuration = 0.030f;
    static constexpr float kSmoothingTimeConstant = 0.020f;
    static constexpr float kAngularDriftMinVelocity = 0.5f;
    static constexpr float kReferenceArmLength = 0.55f;
    static constexpr float kReferenceSlashVelocity = 10.0f;
    static constexpr float kReferenceStabVelocity = 2.0f;

    static SwingVec Sub(const SwingVec& a, const SwingVec& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
    static float Dot(const SwingVec& a, const SwingVec& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
    static float Len(const SwingVec& a) { return std::sqrt(Dot(a, a)); }
    static SwingVec Scale(const SwingVec& a, float s) { return {a.x * s, a.y * s, a.z * s}; }
    static SwingVec Mix(const SwingVec& a, const SwingVec& b, float t) {
        return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
    }
    static float Lerp(float a, float b, float t) { return a + (b - a) * t; }
    static SwingVec Rotate(const SwingQuat& q, const SwingVec& v) { // q * v
        const SwingVec u{q.x, q.y, q.z};
        const SwingVec c1{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
        const SwingVec c2{u.y * c1.z - u.z * c1.y, u.z * c1.x - u.x * c1.z, u.x * c1.y - u.y * c1.x};
        return {v.x + 2.0f * (q.w * c1.x + c2.x), v.y + 2.0f * (q.w * c1.y + c2.y), v.z + 2.0f * (q.w * c1.z + c2.z)};
    }
    static SwingQuat Inverse(const SwingQuat& q) { // glm::inverse = conjugate / dot
        const float d = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
        if (!(d > 0.0f)) return {};
        return {-q.x / d, -q.y / d, -q.z / d, q.w / d};
    }

    void ComputeLocalSignals(const SwingVec& lin, const SwingVec& ang, const SwingQuat& rot, float dt) {
        const SwingQuat inv = Inverse(rot);
        local_lin_vel_ = Rotate(inv, lin);
        local_ang_vel_ = Rotate(inv, ang);
        local_lin_accel_ = dt > 0.0f ? Scale(Sub(local_lin_vel_, prev_local_lin_vel_), 1.0f / dt) : SwingVec{};
        const SwingVec flat{local_ang_vel_.x, local_ang_vel_.y, 0.0f};
        flat_ang_acc_ = dt > 0.0f ? Len(Sub(flat, prev_flat_ang_vel_)) / dt : 0.0f;
        prev_flat_ang_vel_ = flat;
        hand_speed_ = Len(lin);
    }
    float ComputeAngularDrift(const SwingVec& ang, float dt) const {
        const float cur = Len(ang), prev = Len(prev_ang_vel_);
        if (cur < kAngularDriftMinVelocity || prev < kAngularDriftMinVelocity || dt <= 0.0f) return 0.0f;
        const float c = std::clamp(Dot(Scale(ang, 1.0f / cur), Scale(prev_ang_vel_, 1.0f / prev)), -1.0f, 1.0f);
        return std::acos(c) / dt;
    }
    void ComputeSmoothedSignals(float dt) {
        const float alpha = dt > 0.0f ? 1.0f - std::exp(-dt / kSmoothingTimeConstant) : 0.0f;
        smoothed_lin_accel_ = Mix(smoothed_lin_accel_, local_lin_accel_, alpha);
        smoothed_flat_ang_acc_ = Lerp(smoothed_flat_ang_acc_, flat_ang_acc_, alpha);
        smoothed_ang_drift_ = Lerp(smoothed_ang_drift_, angular_drift_, alpha);
        const float slow = dt > 0.0f ? 1.0f - std::exp(-dt / kStabAccSmoothing) : 0.0f;
        smoothed_lin_accel_slow_ = Mix(smoothed_lin_accel_slow_, local_lin_accel_, slow);
    }
    void UpdateArmCalibration(float d) {
        arm_length_ = Lerp(arm_length_, d, d > arm_length_ ? 0.05f : 0.002f);
    }
    void DetectAttackType(const SwingVec& position, const SwingQuat& rotation, int64_t t, float dt) {
        if (locked_ != AttackType::None) return;
        const bool refractory = t < refractory_until_;
        bool stab_gate = false;
        if (Dot(local_lin_vel_, local_lin_vel_) >= 1e-8f && !refractory) {
            const SwingVec dir = Scale(local_lin_vel_, 1.0f / Len(local_lin_vel_));
            const bool direction_ok = std::fabs(dir.z) > kStabLinearSteadiness;
            const bool angular_ok = std::fabs(local_ang_vel_.x) < kStabAngularSteadiness &&
                                    std::fabs(local_ang_vel_.y) < kStabAngularSteadiness;
            const bool impulse_ok = -smoothed_lin_accel_slow_.z > kStabAccThreshold || -local_lin_vel_.z > kStabVelocityThreshold;
            stab_gate = direction_ok && angular_ok && impulse_ok;
            if (stab_gate) {
                if (good_stab_accum_ == 0.0f) locked_position_ = position;
                good_stab_accum_ += dt;
                last_good_stab_ = t;
                if (good_stab_accum_ > kMinGoodStabDuration) {
                    locked_ = AttackType::Stab;
                    peak_velocity_ = 0.0f;
                    lock_time_ = t;
                }
            } else if (t - last_good_stab_ > kGoodSampleGrace) {
                good_stab_accum_ = 0.0f;
            }
        }
        if (!stab_gate && locked_ != AttackType::Stab) {
            const float flat = std::sqrt(local_ang_vel_.x * local_ang_vel_.x + local_ang_vel_.y * local_ang_vel_.y);
            const bool by_accel = !refractory && smoothed_flat_ang_acc_ > kSlashAccThreshold;
            const bool by_velocity = flat > kSlashVelocityThreshold;
            if (by_accel || by_velocity) {
                if (good_swing_accum_ == 0.0f) locked_angle_ = Rotate(rotation, SwingVec{0.0f, 0.0f, 1.0f});
                good_swing_accum_ += dt;
                last_good_swing_ = t;
                if (good_swing_accum_ > kMinGoodSwingDuration) {
                    locked_ = AttackType::Slash;
                    peak_velocity_ = 0.0f;
                    lock_time_ = t;
                }
            } else if (t - last_good_swing_ > kGoodSampleGrace) {
                good_swing_accum_ = 0.0f;
            }
        }
    }
    void CheckAttackSteadiness(int64_t t, float dt) {
        bool bad = false;
        switch (locked_) {
        case AttackType::None:
            return;
        case AttackType::Stab:
            if (Dot(local_lin_vel_, local_lin_vel_) < 1e-8f) {
                bad = true;
            } else {
                const SwingVec dir = Scale(local_lin_vel_, 1.0f / Len(local_lin_vel_));
                const float ang_xy = std::sqrt(local_ang_vel_.x * local_ang_vel_.x + local_ang_vel_.y * local_ang_vel_.y);
                bad = std::fabs(dir.z) < kStabLinearSteadiness || -local_lin_vel_.z < kStabSpeedThreshold ||
                      ang_xy > kStabAngularSteadiness;
            }
            break;
        case AttackType::Slash: {
            const float flat = std::sqrt(local_ang_vel_.x * local_ang_vel_.x + local_ang_vel_.y * local_ang_vel_.y);
            if (smoothed_ang_drift_ > kSlashAccDriftThreshold) bad = true;
            else if (flat < kSlashSpeedThreshold) bad = true;
            break;
        }
        }
        const int64_t lock_grace = std::max<int64_t>(33000000, static_cast<int64_t>(2.5f * smoothed_frame_dt_ * 1e9f));
        if (t - lock_time_ < lock_grace) bad = false;
        if (bad) bad_accum_ += dt;
        else bad_accum_ = std::max(0.0f, bad_accum_ - dt);
        const float max_bad = std::max(kMaxBadDuration, 2.5f * smoothed_frame_dt_);
        if (bad_accum_ >= max_bad) {
            bad_accum_ = 0.0f;
            if (attack_active_) refractory_until_ = t + 250000000; // 250 ms
            if (locked_ == AttackType::Slash) {
                good_swing_accum_ = 0.0f;
                last_good_swing_ = 0;
            } else {
                good_stab_accum_ = 0.0f;
                last_good_stab_ = 0;
            }
            locked_ = AttackType::None;
        }
    }
    void UpdateAttackActivity(const SwingQuat& rotation, const SwingVec& position) {
        if (locked_ == AttackType::None) {
            attack_active_ = false;
            return;
        }
        if (attack_active_) return;
        const float arm_scale = arm_length_ / kReferenceArmLength;
        if (locked_ == AttackType::Stab) {
            if (Len(Sub(position, locked_position_)) > kStabTravelDistance * arm_scale) attack_active_ = true;
        } else {
            const SwingVec z_now = Rotate(rotation, SwingVec{0.0f, 0.0f, 1.0f});
            const float d = std::clamp(Dot(z_now, locked_angle_), -1.0f, 1.0f);
            if (std::acos(d) > kSlashTravelAngle) attack_active_ = true;
        }
    }
    void UpdateSwingPower() {
        if (!attack_active_) {
            swing_power_ = 0.0f;
            return;
        }
        if (locked_ == AttackType::Stab) {
            const float v = std::fabs(local_lin_vel_.z);
            peak_velocity_ = std::max(peak_velocity_, v);
            float straightness = 0.0f;
            if (Dot(local_lin_vel_, local_lin_vel_) >= 1e-8f) straightness = std::fabs(local_lin_vel_.z) / Len(local_lin_vel_);
            const float n = std::clamp((straightness - kStabLinearSteadiness) / (1.0f - kStabLinearSteadiness), 0.0f, 1.0f);
            swing_power_ = std::clamp(peak_velocity_ / kReferenceStabVelocity, 0.0f, 1.0f) * Lerp(0.70f, 1.0f, n);
        } else {
            const float v = std::sqrt(local_ang_vel_.x * local_ang_vel_.x + local_ang_vel_.y * local_ang_vel_.y);
            peak_velocity_ = std::max(peak_velocity_, v);
            swing_power_ = std::clamp(peak_velocity_ / kReferenceSlashVelocity, 0.0f, 1.0f);
        }
    }

    SwingVec prev_local_lin_vel_, prev_flat_ang_vel_, prev_ang_vel_;
    int64_t prev_time_ = 0;
    SwingVec smoothed_lin_accel_, smoothed_lin_accel_slow_;
    float smoothed_flat_ang_acc_ = 0.0f, smoothed_ang_drift_ = 0.0f, smoothed_frame_dt_ = 0.0f;
    SwingVec local_lin_vel_, local_ang_vel_, local_lin_accel_;
    float flat_ang_acc_ = 0.0f, angular_drift_ = 0.0f, hand_speed_ = 0.0f;
    AttackType locked_ = AttackType::None;
    bool attack_active_ = false;
    float good_swing_accum_ = 0.0f, good_stab_accum_ = 0.0f, bad_accum_ = 0.0f;
    int64_t last_good_swing_ = 0, last_good_stab_ = 0, lock_time_ = 0, refractory_until_ = 0;
    SwingVec locked_position_, locked_angle_;
    float swing_power_ = 0.0f, peak_velocity_ = 0.0f, arm_length_ = 0.55f;
};

} // namespace totkvr
