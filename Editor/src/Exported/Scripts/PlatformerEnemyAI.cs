using System;
using System.Numerics;
using CatSplat.SDK;

namespace SampleGame;

/// <summary>
/// Patrolling & chasing animated sentinel enemy for the 3D Platformer example.
/// Drives its Stage 4 Animator State Machine (Patrol / Alert / Chase) via
/// parameter transitions and crossfades.
/// </summary>
[ScriptComponent(DisplayName = "3D Platformer Enemy AI")]
public sealed class PlatformerEnemyAI : EntityBehaviour
{
    [SerializeField(DisplayName = "Patrol Half-Span", Min = 1f, Max = 15f)]
    public float PatrolHalfSpan = 4.2f;

    [SerializeField(DisplayName = "Patrol Speed", Min = 0.5f, Max = 10f)]
    public float PatrolSpeed = 2.2f;

    [SerializeField(DisplayName = "Chase Speed", Min = 1f, Max = 12f)]
    public float ChaseSpeed = 3.9f;

    [SerializeField(DisplayName = "Detect Range", Min = 2f, Max = 20f)]
    public float DetectRange = 5.8f;

    [SerializeField(DisplayName = "Lose Range", Min = 3f, Max = 25f)]
    public float LoseRange = 8.5f;

    private Vector3 _origin;
    private float _patrolDir = 1f;
    private float _yawDeg = 90f;
    private bool _chasing;
    private float _alertPauseTimer;

    public override void OnStart()
    {
        _origin = Self.Position;
        _yawDeg = Self.EulerDegrees.Y;
        Self.SetAnimBool("Chasing", false);
    }

    public override void OnUpdate(float dt)
    {
        if (dt <= 0f || dt > 0.1f) dt = Math.Clamp(dt, 0f, 0.05f);

        Vector3 pos = Self.Position;
        Entity player = World.FindByName("Player");

        bool playerNearby = false;
        Vector3 toPlayer = Vector3.Zero;
        if (player.IsValid)
        {
            Vector3 pPos = player.Position;
            float dy = MathF.Abs(pPos.Y - pos.Y);
            toPlayer = new Vector3(pPos.X - pos.X, 0f, pPos.Z - pos.Z);
            float dist = toPlayer.Length();
            float range = _chasing ? LoseRange : DetectRange;
            // Stay in courtyard territory and ignore the hero when perched on high platforms
            if (dist < range && dy < 1.75f &&
                MathF.Abs(pPos.X - _origin.X) < PatrolHalfSpan + 3.2f &&
                MathF.Abs(pPos.Z - _origin.Z) < 5.5f)
            {
                playerNearby = true;
            }
        }

        if (playerNearby && !_chasing)
        {
            _chasing = true;
            _alertPauseTimer = 0.35f;
            Self.SetAnimTrigger("Alert");
            Self.SetAnimBool("Chasing", true);
        }
        else if (!playerNearby && _chasing)
        {
            _chasing = false;
            Self.SetAnimBool("Chasing", false);
        }

        if (_alertPauseTimer > 0f)
        {
            _alertPauseTimer -= dt;
            if (toPlayer.LengthSquared() > 1e-4f)
            {
                float targetYaw = MathF.Atan2(toPlayer.X, toPlayer.Z) * (180f / MathF.PI);
                _yawDeg = MoveAngleTowards(_yawDeg, targetYaw, 540f * dt);
                Self.EulerDegrees = new Vector3(0f, _yawDeg, 0f);
            }
            return;
        }

        Vector3 moveVec = Vector3.Zero;
        if (_chasing && toPlayer.LengthSquared() > 0.45f * 0.45f)
        {
            Vector3 dir = Vector3.Normalize(toPlayer);
            moveVec = dir * ChaseSpeed;
        }
        else
        {
            // Patrol back and forth along X around _origin
            float targetX = _origin.X + _patrolDir * PatrolHalfSpan;
            float dx = targetX - pos.X;
            float dz = _origin.Z - pos.Z;
            if (MathF.Abs(dx) < 0.25f)
            {
                _patrolDir = -_patrolDir;
            }
            Vector3 dir = new(dx, 0f, dz);
            if (dir.LengthSquared() > 1e-4f)
            {
                moveVec = Vector3.Normalize(dir) * PatrolSpeed;
            }
        }

        pos.X += moveVec.X * dt;
        pos.Z += moveVec.Z * dt;
        // Clamp to courtyard floor bounds
        pos.X = Math.Clamp(pos.X, _origin.X - PatrolHalfSpan - 2.5f, _origin.X + PatrolHalfSpan + 2.5f);
        pos.Z = Math.Clamp(pos.Z, _origin.Z - 4.5f, _origin.Z + 4.5f);

        if (moveVec.LengthSquared() > 0.01f)
        {
            float targetYaw = MathF.Atan2(moveVec.X, moveVec.Z) * (180f / MathF.PI);
            _yawDeg = MoveAngleTowards(_yawDeg, targetYaw, 420f * dt);
        }

        Self.Position = pos;
        Self.EulerDegrees = new Vector3(0f, _yawDeg, 0f);
    }

    private static float MoveAngleTowards(float current, float target, float maxDelta)
    {
        float delta = ((target - current + 540f) % 360f) - 180f;
        if (MathF.Abs(delta) <= maxDelta) return target;
        return current + MathF.Sign(delta) * maxDelta;
    }
}
