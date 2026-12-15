using System.Numerics;
using CatSplat.SDK;

namespace SampleGame;

[ScriptComponent(DisplayName = "C# Spinner")]
public sealed class SpinnerBehaviour : EntityBehaviour
{
    [SerializeField(DisplayName = "Degrees / Sec", Min = -360f, Max = 360f)]
    public float SpinSpeed = 90.0f;

    public override void OnStart()
    {
        Self.Log("SpinnerBehaviour.OnStart running in C#!");
        if (!Self.HasComponent("LightComponent"))
        {
            Self.AddComponent("LightComponent");
        }
        Self.SetFloat("LightComponent", "intensity", 55.0f);
    }

    public override void OnUpdate(float dt)
    {
        var rot = Self.EulerDegrees;
        rot.Y += SpinSpeed * dt;
        Self.EulerDegrees = rot;
    }
}
