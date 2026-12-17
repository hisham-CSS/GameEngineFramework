using System;
using System.Numerics;
using CatSplat.SDK;

namespace SampleGame;

/// <summary>
/// Responsive 3D platformer character controller powered by Stage 4's Animator
/// State Machine (1D Locomotion Blend Tree + Jump/Celebrate crossfades),
/// Jolt/PhysX raycast ground & wall detection, coyote time, double-jump,
/// collectible stars, and smooth third-person follow camera.
/// </summary>
[ScriptComponent(DisplayName = "3D Platformer Hero")]
public sealed class PlatformerHeroController : EntityBehaviour
{
    [SerializeField(DisplayName = "Move Speed", Min = 1f, Max = 20f)]
    public float MoveSpeed = 6.5f;

    [SerializeField(DisplayName = "Jump Speed", Min = 2f, Max = 25f)]
    public float JumpSpeed = 10.5f;

    [SerializeField(DisplayName = "Gravity", Min = 5f, Max = 60f)]
    public float Gravity = 26.0f;

    [SerializeField(DisplayName = "Camera Offset")]
    public Vector3 CameraOffset = new(0f, 5.2f, 9.5f);

    [SerializeField(DisplayName = "Camera Smooth", Min = 1f, Max = 20f)]
    public float CameraSmooth = 7.5f;

    [SerializeField(DisplayName = "Stars Collected")]
    public int StarsCollected = 0;

    private Vector3 _spawnPos;
    private float _velY;
    private float _yawDeg = 180f;
    private bool _grounded = true;
    private float _coyoteTimer;
    private int _airJumpsLeft = 1;
    private float _knockbackTimer;
    private Vector3 _knockbackVel;
    private bool _celebrated;
    private float _animSpeed;

    private readonly string[] _starNames = { "StarCrystal_1", "StarCrystal_2", "StarCrystal_3" };
    private readonly bool[] _starTaken = new bool[3];

    public override void OnStart()
    {
        _spawnPos = Self.Position;
        _yawDeg = Self.EulerDegrees.Y;
        Self.SetAnimBool("Grounded", true);
        Self.SetAnimFloat("Speed", 0f);
        Self.Log("3D Platformer ready! WASD/Arrows to move, Space to jump (double-jump enabled). Collect all 3 Star Crystals!");
    }

    public override void OnUpdate(float dt)
    {
        if (dt <= 0f || dt > 0.1f) dt = Math.Clamp(dt, 0f, 0.05f);

        Vector3 pos = Self.Position;

        // 1. Read WASD / Arrow / Gamepad axes (MoveForward +1 goes into screen along -Z)
        float inputX = Input.GetAxis("MoveRight");
        float inputZ = -Input.GetAxis("MoveForward");
        Vector3 moveDir = new(inputX, 0f, inputZ);
        float inputMag = moveDir.Length();
        if (inputMag > 1f)
        {
            moveDir /= inputMag;
            inputMag = 1f;
        }

        // 2. Compute horizontal displacement (including brief enemy knockback)
        Vector3 horizVel = moveDir * MoveSpeed;
        if (_knockbackTimer > 0f)
        {
            _knockbackTimer -= dt;
            horizVel = _knockbackVel;
        }

        // Wall-slide check at waist height so the hero never clips through pillars/walls
        if (horizVel.LengthSquared() > 0.01f)
        {
            Vector3 step = horizVel * dt;
            Vector3 tryX = new(step.X, 0f, 0f);
            if (MathF.Abs(step.X) > 1e-4f && !IsBlockedHorizontally(pos, new Vector3(MathF.Sign(step.X), 0f, 0f), MathF.Abs(step.X) + 0.36f))
            {
                pos.X += tryX.X;
            }
            Vector3 tryZ = new(0f, 0f, step.Z);
            if (MathF.Abs(step.Z) > 1e-4f && !IsBlockedHorizontally(pos, new Vector3(0f, 0f, MathF.Sign(step.Z)), MathF.Abs(step.Z) + 0.36f))
            {
                pos.Z += tryZ.Z;
            }
        }

        // Smoothly rotate hero to face movement direction (+Z is hero forward)
        if (inputMag > 0.1f && _knockbackTimer <= 0f)
        {
            float targetYaw = MathF.Atan2(moveDir.X, moveDir.Z) * (180f / MathF.PI);
            _yawDeg = MoveAngleTowards(_yawDeg, targetYaw, 620f * dt);
        }

        // 3. Jump + coyote time + double jump
        if (_grounded)
        {
            _coyoteTimer = 0.12f;
            _airJumpsLeft = 1;
        }
        else
        {
            _coyoteTimer = MathF.Max(0f, _coyoteTimer - dt);
        }

        if (Input.WasActionPressed("Jump"))
        {
            if (_coyoteTimer > 0f)
            {
                _velY = JumpSpeed;
                _grounded = false;
                _coyoteTimer = 0f;
            }
            else if (_airJumpsLeft > 0)
            {
                _velY = JumpSpeed * 0.92f;
                _airJumpsLeft--;
                Self.PlayAnimation("Jump", 0.08f);
            }
        }

        // 4. Vertical integration & multi-probe raycast ground landing
        _velY -= Gravity * dt;
        float nextY = pos.Y + _velY * dt;

        bool hitGround = ProbeGround(new Vector3(pos.X, pos.Y, pos.Z), out float groundY);
        if (_velY <= 0f && hitGround && nextY <= groundY + 0.06f && pos.Y >= groundY - 0.45f)
        {
            pos.Y = groundY;
            _velY = 0f;
            _grounded = true;
        }
        else
        {
            pos.Y = nextY;
            _grounded = false;
        }

        // Respawn cleanly if the hero jumps off the floating courtyard
        if (pos.Y < -7.5f)
        {
            pos = _spawnPos + new Vector3(0f, 0.5f, 0f);
            _velY = 0f;
            _grounded = false;
            Self.Log("Respawned at Courtyard Start.");
        }

        Self.Position = pos;
        Self.EulerDegrees = new Vector3(0f, _yawDeg, 0f);

        // 5. Drive Stage 4 Animator State Machine parameters with smooth speed damping
        float targetAnimSpeed = _grounded ? inputMag : 0f;
        _animSpeed += (targetAnimSpeed - _animSpeed) * MathF.Min(1f, 14f * dt);
        if (_animSpeed < 0.01f) _animSpeed = 0f;
        Self.SetAnimBool("Grounded", _grounded);
        Self.SetAnimFloat("Speed", _animSpeed);

        // 6. Check Star Crystal collectibles
        CheckCollectibles(pos);

        // 7. Check interaction with PatrolEnemy
        CheckEnemyInteraction(pos);

        // 8. Smooth third-person follow camera
        UpdateFollowCamera(pos, dt);
    }

    private bool ProbeGround(Vector3 pos, out float highestGroundY)
    {
        highestGroundY = -1e6f;
        bool found = false;
        const float probeStartY = 0.70f;
        const float maxRayDist = 1.35f;

        // Center + 4 foot perimeter probes so platform ledges feel fair
        ReadOnlySpan<Vector2> offsets = stackalloc Vector2[]
        {
            new(0f, 0f),
            new(0.24f, 0f),
            new(-0.24f, 0f),
            new(0f, 0.24f),
            new(0f, -0.24f),
        };

        for (int i = 0; i < offsets.Length; i++)
        {
            Vector3 origin = new(pos.X + offsets[i].X, pos.Y + probeStartY, pos.Z + offsets[i].Y);
            if (Physics.Raycast(origin, new Vector3(0f, -1f, 0f), maxRayDist, out var hit))
            {
                if (hit.Normal.Y > 0.5f && hit.Point.Y > highestGroundY)
                {
                    highestGroundY = hit.Point.Y;
                    found = true;
                }
            }
        }
        return found;
    }

    private static bool IsBlockedHorizontally(Vector3 pos, Vector3 dir, float dist)
    {
        Vector3 waist = new(pos.X, pos.Y + 0.65f, pos.Z);
        if (Physics.Raycast(waist, dir, dist, out var hit) && MathF.Abs(hit.Normal.Y) < 0.45f)
            return true;
        Vector3 chest = new(pos.X, pos.Y + 1.25f, pos.Z);
        if (Physics.Raycast(chest, dir, dist, out hit) && MathF.Abs(hit.Normal.Y) < 0.45f)
            return true;
        return false;
    }

    private void CheckCollectibles(Vector3 heroPos)
    {
        for (int i = 0; i < _starNames.Length; i++)
        {
            if (_starTaken[i]) continue;
            Entity star = World.FindByName(_starNames[i]);
            if (!star.IsValid) continue;

            Vector3 diff = star.Position - (heroPos + new Vector3(0f, 0.9f, 0f));
            if (diff.LengthSquared() < 1.35f * 1.35f)
            {
                _starTaken[i] = true;
                StarsCollected++;
                star.Scale = Vector3.Zero;
                star.Position = new Vector3(0f, -100f, 0f);
                Self.Log($"Collected Star Crystal ({StarsCollected}/{_starNames.Length})!");
                if (StarsCollected >= _starNames.Length && !_celebrated)
                {
                    _celebrated = true;
                    Self.SetAnimTrigger("Celebrate");
                    Self.Log("All Star Crystals collected! Area cleared!");
                }
            }
        }
    }

    private void CheckEnemyInteraction(Vector3 heroPos)
    {
        Entity enemy = World.FindByName("PatrolEnemy");
        if (!enemy.IsValid) return;

        Vector3 ePos = enemy.Position;
        float dx = heroPos.X - ePos.X;
        float dz = heroPos.Z - ePos.Z;
        float horizDistSq = dx * dx + dz * dz;

        if (horizDistSq < 0.95f * 0.95f)
        {
            float dy = heroPos.Y - ePos.Y;
            if (_velY < -0.5f && dy > 0.65f && dy < 1.85f)
            {
                // Mario-style stomp bounce!
                _velY = JumpSpeed * 0.88f;
                _grounded = false;
                _airJumpsLeft = 1;
                enemy.SetAnimTrigger("Alert");
                Self.Log("Bounced off Sentinel Bot!");
            }
            else if (MathF.Abs(dy) < 0.85f && _knockbackTimer <= 0f)
            {
                Vector3 push = new(dx, 0f, dz);
                if (push.LengthSquared() < 1e-4f) push = new Vector3(0f, 0f, 1f);
                push = Vector3.Normalize(push);
                _knockbackVel = push * 7.5f;
                _knockbackTimer = 0.25f;
                _velY = 5.0f;
                _grounded = false;
                Self.Log("Bumped by Sentinel Bot!");
            }
        }
    }

    private void UpdateFollowCamera(Vector3 heroPos, float dt)
    {
        Entity cam = World.FindByName("Main Camera");
        if (!cam.IsValid) return;

        Vector3 desired = heroPos + CameraOffset;
        float t = 1f - MathF.Exp(-CameraSmooth * dt);
        cam.Position = Vector3.Lerp(cam.Position, desired, t);
        cam.EulerDegrees = new Vector3(-23f, 0f, 0f);
    }

    private static float MoveAngleTowards(float current, float target, float maxDelta)
    {
        float delta = ((target - current + 540f) % 360f) - 180f;
        if (MathF.Abs(delta) <= maxDelta) return target;
        return current + MathF.Sign(delta) * maxDelta;
    }
}
