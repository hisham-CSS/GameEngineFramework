using System.Numerics;
using CatSplat.SDK;

namespace SampleGame;

// Gameplay API v2 reference controller: demonstrates Input, Physics (AddImpulse,
// AddForce, Velocity, Raycast, OnCollision), and all 6 [SerializeField] types.
[ScriptComponent(DisplayName = "C# Player Controller")]
public sealed class PlayerControllerBehaviour : EntityBehaviour
{
    [SerializeField(DisplayName = "Move Speed", Min = 0f, Max = 50f)]
    public float MoveSpeed = 8.0f;

    [SerializeField(DisplayName = "Can Jump")]
    public bool CanJump = true;

    [SerializeField(DisplayName = "Max Jumps", Min = 0f, Max = 5f)]
    public int MaxJumps = 2;

    [SerializeField(DisplayName = "Spawn Offset")]
    public Vector3 SpawnOffset = new(0f, 1.5f, 0f);

    [SerializeField(DisplayName = "Tint Color")]
    public Color TintColor = new(0.2f, 0.8f, 1.0f, 1.0f);

    [SerializeField(DisplayName = "Tag Label")]
    public string TagLabel = "Player";

    [SerializeField(DisplayName = "Collision Count")]
    public int CollisionCount = 0;

    [SerializeField(DisplayName = "Last Ray Hit Dist")]
    public float LastRayHitDistance = -1.0f;

    public override void OnStart()
    {
        Self.Position += SpawnOffset;
    }

    public override void OnFixedUpdate(float fixedDt)
    {
        float moveX = Input.GetAxis("MoveRight");
        float moveZ = Input.GetAxis("MoveForward");
        if (moveX != 0f || moveZ != 0f)
        {
            Self.AddForce(new Vector3(moveX * MoveSpeed * 10f, 0f, -moveZ * MoveSpeed * 10f));
        }

        if (CanJump && MaxJumps > 0 && Input.WasActionPressed("Jump"))
        {
            Self.AddImpulse(new Vector3(0f, 6.0f, 0f));
        }

        if (Physics.Raycast(Self.Position, new Vector3(0f, -1f, 0f), 20.0f, out var hit))
        {
            LastRayHitDistance = hit.Distance;
        }
    }

    public override void OnCollision(CollisionInfo collision)
    {
        if (collision.IsBegin)
        {
            CollisionCount++;
        }
    }
}
