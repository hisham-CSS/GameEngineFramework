using System;
using System.Numerics;
using CatSplat.SDK;

namespace SampleGame;

/// <summary>
/// Gently spins and floats a collectible Star Crystal in the 3D Platformer arena.
/// </summary>
[ScriptComponent(DisplayName = "Star Crystal Spin")]
public sealed class StarCrystalSpin : EntityBehaviour
{
    [SerializeField(DisplayName = "Spin Speed (deg/s)", Min = 0f, Max = 360f)]
    public float SpinSpeed = 110.0f;

    [SerializeField(DisplayName = "Bob Amplitude", Min = 0f, Max = 1f)]
    public float BobAmplitude = 0.22f;

    [SerializeField(DisplayName = "Bob Speed", Min = 0f, Max = 10f)]
    public float BobSpeed = 2.6f;

    private float _baseY;
    private float _phase;
    private bool _captured;

    public override void OnStart()
    {
        _baseY = Self.Position.Y;
        _phase = (Self.Position.X + Self.Position.Z) * 0.4f;
        _captured = true;
    }

    public override void OnUpdate(float dt)
    {
        if (!_captured) OnStart();
        if (Self.Scale.LengthSquared() < 0.001f) return; // collected

        _phase += dt * BobSpeed;
        Vector3 pos = Self.Position;
        pos.Y = _baseY + MathF.Sin(_phase) * BobAmplitude;
        Self.Position = pos;

        Vector3 rot = Self.EulerDegrees;
        rot.Y = (rot.Y + SpinSpeed * dt) % 360f;
        Self.EulerDegrees = rot;
    }
}
