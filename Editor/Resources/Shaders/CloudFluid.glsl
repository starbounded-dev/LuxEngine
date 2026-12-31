#version 460 core
#pragma stage : comp

// Grows one cloud with an incompressible Navier-Stokes simulation (Stam's stable fluids with MacCormack
// advection and vorticity confinement) coupled to warm-air buoyancy and condensation, then writes the
// condensed water into the cloud's slab of the shape atlas. Driven by Renderer/Clouds/CloudFluidSim.
// The simulation runs in the cloud's own box, in metres; the box walls are closed.

layout(local_size_x = 4, local_size_y = 4, local_size_z = 4) in;

#define CLOUD_SHAPE_BAKE
#include <CloudDensity.glslh>

layout(r8, set = 1, binding = 257) uniform writeonly image3D o_CloudShapeVolume;

// Seven grids of N^3 half-float vec4 (packed in uvec2), one after another. Velocity: xyz m/s, w warmth (K above the surrounding air at
// that height). Water: x vapour, y condensed (both as a share of saturation at the cloud base).
layout(std430, set = 1, binding = 259) buffer CloudFluidState
{
	uvec2 Cells[];
} u_Fluid;

layout(push_constant) uniform CloudFluidSettings
{
	uvec4 Target; // cloud index, cells per side, mode, velocity slot the step starts from (0 or 1)
	vec4 Params;  // time step (s), turbulence 0..1, seed, red or black (pressure)
} u_Sim;

const uint ModeInit = 0u;
const uint ModeCurl = 1u;
const uint ModeForces = 2u;
const uint ModeAdvect = 3u;
const uint ModeCorrect = 4u;
const uint ModeDivergence = 5u;
const uint ModePressure = 6u;
const uint ModeProject = 7u;
const uint ModeWater = 8u;
const uint ModePublish = 9u;

// Grid slots. The velocity and water the step starts from are in 0/1 or 2/3; the step ends in the other pair.
const uint SlotAux = 4u; // x pressure, y divergence, w curl length
const uint SlotForwardVelocity = 5u;
const uint SlotForwardWater = 6u;

const float Gravity = 9.81;
const float LatentWarming = 2.0;      // K gained when a unit of vapour condenses
const float Stability = 0.008;        // K per metre: how much a rising parcel loses against the air around it
const float SaturationHeight = 0.7;   // share of the box height over which the air holds e times less water

int Size() { return int(u_Sim.Target.y); }

uint Index(uint slot, ivec3 cell)
{
	const int n = Size();
	cell = clamp(cell, ivec3(0), ivec3(n - 1));
	return slot * uint(n * n * n) + uint(cell.x + n * (cell.y + n * cell.z));
}

vec4 Load(uint slot, ivec3 cell)
{
	const uvec2 packed = u_Fluid.Cells[Index(slot, cell)];
	return vec4(unpackHalf2x16(packed.x), unpackHalf2x16(packed.y));
}
void Store(uint slot, ivec3 cell, vec4 value) { u_Fluid.Cells[Index(slot, cell)] = uvec2(packHalf2x16(value.xy), packHalf2x16(value.zw)); }

uint VelocitySlot(bool next) { return (u_Sim.Target.w ^ (next ? 1u : 0u)) * 2u; }
uint WaterSlot(bool next) { return VelocitySlot(next) + 1u; }

// Trilinear lookup at a position in cells (0 is the first cell's centre), with the eight values' range.
vec4 Sample(uint slot, vec3 position, out vec4 lowest, out vec4 highest)
{
	const vec3 p = clamp(position, vec3(0.0), vec3(float(Size() - 1)));
	const ivec3 base = ivec3(floor(p));
	const vec3 f = p - vec3(base);
	vec4 corner[8];
	for (int i = 0; i < 8; i++)
		corner[i] = Load(slot, base + ivec3(i & 1, (i >> 1) & 1, i >> 2));
	lowest = corner[0];
	highest = corner[0];
	for (int i = 1; i < 8; i++)
	{
		lowest = min(lowest, corner[i]);
		highest = max(highest, corner[i]);
	}
	return mix(mix(mix(corner[0], corner[1], f.x), mix(corner[2], corner[3], f.x), f.y),
		mix(mix(corner[4], corner[5], f.x), mix(corner[6], corner[7], f.x), f.y), f.z);
}

float Hash(ivec3 p)
{
	uint h = uint(p.x) * 73856093u ^ uint(p.y) * 19349663u ^ uint(p.z) * 83492791u ^ uint(u_Sim.Params.z) * 2654435761u;
	h = (h ^ (h >> 16)) * 0x7feb352du;
	h = (h ^ (h >> 15)) * 0x846ca68bu;
	return float((h ^ (h >> 16)) & 0x00ffffffu) / 16777216.0;
}

// Smooth seeded noise, 0..1, one feature per unit.
float ValueNoise(vec3 p)
{
	const ivec3 i = ivec3(floor(p));
	vec3 f = p - vec3(i);
	f = f * f * (3.0 - 2.0 * f);
	return mix(mix(mix(Hash(i), Hash(i + ivec3(1, 0, 0)), f.x), mix(Hash(i + ivec3(0, 1, 0)), Hash(i + ivec3(1, 1, 0)), f.x), f.y),
		mix(mix(Hash(i + ivec3(0, 0, 1)), Hash(i + ivec3(1, 0, 1)), f.x), mix(Hash(i + ivec3(0, 1, 1)), Hash(i + ivec3(1, 1, 1)), f.x), f.y), f.z);
}

float AuthoredShape(vec3 local)
{
	const uvec2 range = u_CloudData.Clouds[u_Sim.Target.x].Range.xy;
	const float softness = u_CloudData.Clouds[u_Sim.Target.x].ExtentsSoftness.w;
	float shape = 0.0;
	for (uint i = range.x; i < range.x + range.y; i++)
		shape = max(shape, CloudEllipsoidShape(i, softness, local));
	return shape;
}

float Saturation(float height) { return exp(-height / SaturationHeight); }

vec3 Curl(uint slot, ivec3 cell, vec3 h)
{
	const vec3 dx = (Load(slot, cell + ivec3(1, 0, 0)).xyz - Load(slot, cell - ivec3(1, 0, 0)).xyz) / (2.0 * h.x);
	const vec3 dy = (Load(slot, cell + ivec3(0, 1, 0)).xyz - Load(slot, cell - ivec3(0, 1, 0)).xyz) / (2.0 * h.y);
	const vec3 dz = (Load(slot, cell + ivec3(0, 0, 1)).xyz - Load(slot, cell - ivec3(0, 0, 1)).xyz) / (2.0 * h.z);
	return vec3(dy.z - dz.y, dz.x - dx.z, dx.y - dy.x);
}

void main()
{
	const ivec3 cell = ivec3(gl_GlobalInvocationID);
	const int n = Size();
	if (any(greaterThanEqual(cell, ivec3(n))))
		return;

	const uint mode = u_Sim.Target.z;
	const float dt = u_Sim.Params.x;
	const vec3 extents = u_CloudData.Clouds[u_Sim.Target.x].ExtentsSoftness.xyz;
	const vec3 h = 2.0 * extents / float(n); // cell size, metres
	const vec3 unit = (vec3(cell) + 0.5) / float(n);
	const vec3 local = (unit * 2.0 - 1.0) * extents;

	if (mode == ModeInit)
	{
		// The authored ellipsoids start as warm, saturated, partly condensed air. Noise breaks the symmetry.
		const float shape = AuthoredShape(local);
		const float noise = ValueNoise(unit * 7.0);
		const float fine = ValueNoise(unit * 17.0 + 31.0);
		const float warmth = shape * (0.3 + 1.6 * noise * noise + 0.6 * fine);
		for (uint slot = 0u; slot < 7u; slot++)
			Store(slot, cell, vec4(0.0));
		Store(0u, cell, vec4(0.0, 0.0, 0.0, warmth));
		Store(1u, cell, vec4(shape * Saturation(unit.y), shape * (0.35 + 0.65 * fine), 0.0, 0.0));
	}
	else if (mode == ModeCurl)
	{
		Store(SlotAux, cell, vec4(0.0, 0.0, 0.0, length(Curl(VelocitySlot(false), cell, h))));
	}
	else if (mode == ModeForces)
	{
		vec4 velocity = Load(VelocitySlot(false), cell);
		const vec4 water = Load(WaterSlot(false), cell);
		// Warm and moist air is light, carried water is heavy.
		float lift = Gravity * (velocity.w / 300.0 + 0.002 * water.x - 0.004 * water.y);
		velocity.y += lift * dt;
		// Vorticity confinement: give back the small whirls the grid smooths away.
		const vec3 gradient = vec3(Load(SlotAux, cell + ivec3(1, 0, 0)).w - Load(SlotAux, cell - ivec3(1, 0, 0)).w,
			Load(SlotAux, cell + ivec3(0, 1, 0)).w - Load(SlotAux, cell - ivec3(0, 1, 0)).w,
			Load(SlotAux, cell + ivec3(0, 0, 1)).w - Load(SlotAux, cell - ivec3(0, 0, 1)).w) / (2.0 * h);
		if (dot(gradient, gradient) > 1e-12)
		{
			const vec3 direction = normalize(gradient);
			const vec3 whirl = Curl(VelocitySlot(false), cell, h);
			velocity.xyz += cross(direction, whirl) * (0.6 * u_Sim.Params.y * min(h.x, min(h.y, h.z))) * dt;
		}
		// Advection reads this forced velocity.
		Store(SlotForwardVelocity, cell, velocity);
	}
	else if (mode == ModeAdvect)
	{
		// Semi-Lagrangian: where was what is here now.
		const vec3 v = Load(SlotForwardVelocity, cell).xyz;
		const vec3 from = vec3(cell) - v * dt / h;
		vec4 low, high;
		Store(VelocitySlot(true), cell, Sample(SlotForwardVelocity, from, low, high));
		Store(SlotForwardWater, cell, Sample(WaterSlot(false), from, low, high));
	}
	else if (mode == ModeCorrect)
	{
		// MacCormack: advect the result back, take half the round-trip error off, stay within the source range.
		const vec3 v = Load(SlotForwardVelocity, cell).xyz;
		const vec3 from = vec3(cell) - v * dt / h;
		const vec3 to = vec3(cell) + v * dt / h;
		vec4 low, high, unused, unusedToo;
		const vec4 back = Sample(SlotForwardWater, to, unused, unusedToo);
		Sample(WaterSlot(false), from, low, high);
		Store(WaterSlot(true), cell, clamp(Load(SlotForwardWater, cell) + 0.5 * (Load(WaterSlot(false), cell) - back), low, high));
	}
	else if (mode == ModeDivergence)
	{
		const uint slot = VelocitySlot(true);
		const bool wallX = cell.x == 0 || cell.x == n - 1;
		const float divergence = (Load(slot, cell + ivec3(1, 0, 0)).x - Load(slot, cell - ivec3(1, 0, 0)).x) / (2.0 * h.x)
			+ (Load(slot, cell + ivec3(0, 1, 0)).y - Load(slot, cell - ivec3(0, 1, 0)).y) / (2.0 * h.y)
			+ (Load(slot, cell + ivec3(0, 0, 1)).z - Load(slot, cell - ivec3(0, 0, 1)).z) / (2.0 * h.z);
		Store(SlotAux, cell, vec4(0.0, divergence, 0.0, 0.0));
	}
	else if (mode == ModePressure)
	{
		// Red-black Gauss-Seidel with over-relaxation, weighted for cells that are not cubes.
		if (((cell.x + cell.y + cell.z) & 1) != int(u_Sim.Params.w))
			return;
		const vec3 w = 1.0 / (h * h);
		const float sum = w.x * (Load(SlotAux, cell + ivec3(1, 0, 0)).x + Load(SlotAux, cell - ivec3(1, 0, 0)).x)
			+ w.y * (Load(SlotAux, cell + ivec3(0, 1, 0)).x + Load(SlotAux, cell - ivec3(0, 1, 0)).x)
			+ w.z * (Load(SlotAux, cell + ivec3(0, 0, 1)).x + Load(SlotAux, cell - ivec3(0, 0, 1)).x);
		vec4 aux = Load(SlotAux, cell);
		aux.x = mix(aux.x, (sum - aux.y) / (2.0 * (w.x + w.y + w.z)), 1.7);
		Store(SlotAux, cell, aux);
	}
	else if (mode == ModeProject)
	{
		vec4 velocity = Load(VelocitySlot(true), cell);
		velocity.xyz -= vec3(Load(SlotAux, cell + ivec3(1, 0, 0)).x - Load(SlotAux, cell - ivec3(1, 0, 0)).x,
			Load(SlotAux, cell + ivec3(0, 1, 0)).x - Load(SlotAux, cell - ivec3(0, 1, 0)).x,
			Load(SlotAux, cell + ivec3(0, 0, 1)).x - Load(SlotAux, cell - ivec3(0, 0, 1)).x) / (2.0 * h);
		if (cell.x == 0 || cell.x == n - 1)
			velocity.x = 0.0;
		if (cell.y == 0 || cell.y == n - 1)
			velocity.y = 0.0;
		if (cell.z == 0 || cell.z == n - 1)
			velocity.z = 0.0;
		Store(VelocitySlot(true), cell, velocity);
	}
	else if (mode == ModeWater)
	{
		vec4 velocity = Load(VelocitySlot(true), cell);
		vec4 water = Load(WaterSlot(true), cell);
		// A parcel that rose lost warmth against the air around it.
		velocity.w -= Stability * velocity.y * dt;
		// Condense what the air cannot hold; evaporate droplets in dry air.
		const float excess = water.x - Saturation(unit.y);
		const float change = excess > 0.0 ? excess : -min(water.y, -excess * 0.15);
		water.x -= change;
		water.y += change;
		velocity.w += LatentWarming * change;
		// The ground keeps feeding warm, moist air into the bottom of the authored shape.
		if (unit.y < 0.35)
		{
			const float shape = AuthoredShape(local);
			if (shape > 0.0)
			{
				const float pulse = ValueNoise(vec3(unit.x * 9.0, unit.z * 9.0, float(u_Sim.Params.w) * dt * 0.08));
				velocity.w = max(velocity.w, shape * 2.0 * pulse * pulse);
				water.x = max(water.x, shape * Saturation(unit.y) * (0.95 + 0.25 * pulse));
			}
		}
		// Damp everything near the walls, so the closed box does not show in the cloud.
		const vec3 edge = min(unit, 1.0 - unit);
		const float inside = smoothstep(0.0, 0.1, min(edge.x, min(edge.y, edge.z)));
		velocity.xyz *= mix(0.7, 1.0, inside);
		water.y *= mix(0.85, 1.0, inside);
		Store(VelocitySlot(true), cell, velocity);
		Store(WaterSlot(true), cell, water);
	}
	else if (mode == ModePublish)
	{
		const vec3 edge = min(unit, 1.0 - unit);
		const float inside = smoothstep(0.0, 0.08, min(edge.x, min(edge.y, edge.z)));
		const float condensed = Load(WaterSlot(false), cell).y;
		const float density = smoothstep(0.03, 0.45, condensed) * inside;
		const uint slab = u_CloudData.Clouds[u_Sim.Target.x].Range.z;
		imageStore(o_CloudShapeVolume, ivec3(cell.xy, cell.z + int(slab) * n), vec4(density));
	}
}
