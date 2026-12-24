#ifndef __LOOK_HLSLI__
#define __LOOK_HLSLI__

// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): the look of the whole picture and of
// the distance. Our own maths from textbook formulas; see src/Features/Look.h for what it is and its switches, and
// src/Dovakarn/LookAir.h, which works out every number here (the two layouts must match).

#include "Common/Color.hlsli"

#if defined(VSHADER)  // (the grass's; b13 is the wind's there)
#	define LOOK_SLOT b3
#else
#	define LOOK_SLOT b13
#endif

cbuffer LookPerFrame : register(LOOK_SLOT)
{
	float4 LookGrade : packoffset(c0);      // how much of the day grade (0: today's picture), colour, where the soft top starts, 1 / the square of the light that comes out white
	float4 LookMist : packoffset(c1);       // how much of ours the mist round far mountains has, its share of the haze, its light on top; w: how much light shade gets at noon
	float4 LookAirRate : packoffset(c2);    // thickness a unit for red, green, blue; the distance where our air starts
	float4 LookAirShape : packoffset(c3);   // 1 / the height over which it thins, how far it may thicken downwards, 1: on, g of the glow
	float4 LookAirDeep : packoffset(c4);    // its colour while there is little of it; the units over which it gathers
	float4 LookAirColour : packoffset(c5);  // what it ends in; w: how far moonlit things turn blue
	float4 LookGlow : packoffset(c6);       // the sun's light in it; w: our own clouds' light (Clouds.hlsli)
	float4 LookSun : packoffset(c7);        // where the sun is; w: how much far contrast is taken out
	float4 LookFog : packoffset(c8);        // the game's own fog (the shader's own numbers are ours by now)
	float4 LookFogNear : packoffset(c9);    // w: what it hides at the start of our air (only the DLL needs it)
	float4 LookFogFar : packoffset(c10);    // w: how much brighter the open sky is than the light it gives the land
	float4 LookSharpen : packoffset(c11);   // device depth where it starts to ease off, 1 / the way to where it is done, share left, 1: on
	float4 LookParts : packoffset(c12);     // light through far leaves, the edge of far snow, the sky's dither, grass
	float4 LookField : packoffset(c13);     // how far one stretch of grass differs from the next, the kind of it, its height, one to spare
	float4 LookFire : packoffset(c14);      // how far fire keeps its colour, device depth where that starts to fade, 1 / the way to where it is gone, 1: the sun is up
	float4 LookEye : packoffset(c15);       // by day: the most light a view that is dark all over gains, how light it is where that starts, 1 / the way to where it has all of it, 1: show it
};

namespace Look
{
	// How strong a light comes out by day: a soft top in place of a wall at white. What is darker stays: shade, and the light of a torch in it
	float3 Bend(float3 light)
	{
		float width = 1 - LookGrade.z;
		float3 over = max(0, light - LookGrade.z) / width;
		return min(light, LookGrade.z) + width * min(1, over * (1 + over * LookGrade.w) / (1 + over));
	}

	// Today's picture in, ours out. Bent by its strongest colour, the other two with it, so that grass stays gold and snow blue;
	// what is far hotter than white (fire, the sun on water) burns out to white as it does today
	float3 Grade(float3 colour)
	{
		colour = max(0, lerp(Color::RGBToLuminance(colour), colour, LookGrade.y));
		float strongest = max(max(colour.x, colour.y), max(colour.z, 1e-5));
		return lerp(colour * (Bend(strongest).x / strongest), Bend(colour), smoothstep(1.6, 4, strongest));
	}

	// Shade at noon is dim, never black: what the game's curve pushes to nothing near by (a wall that sees little sky, the inside of a gate) gets up to
	// twice its light back, and what is brighter than a fifth of white, or 14,000 units away, stays to the bit. Its own colour, only brighter; what
	// was darker stays darker. No depth at all (0) counts as far, as with fire
	float3 Shade(float3 colour, float depth)
	{
		float dark = saturate(1 - Color::RGBToLuminance(colour) / 0.22), near = depth > 0 ? 1 - saturate((depth - LookFire.y) * LookFire.z) : 0;
		return colour * (1 + LookMist.w * near * dark * dark);
	}

	// An eye that has been in a wood for a minute sees it bright. The game's own eye stops long before that: a view that is dark all over by day (a
	// wood, a ravine) gains light, what is near white in it does not, and a view with sky or sunlit land in it stays to the bit. The number is the
	// game's own, which follows the view over a second or two
	float3 Eye(float3 colour, float view)
	{
		float dark = saturate((LookEye.y - view) * LookEye.z), strongest = max(colour.x, max(colour.y, colour.z));
		return colour * (1 + LookEye.x * dark * dark * (3 - 2 * dark) * (1 - smoothstep(0.35, 1, strongest)));
	}

	// By moonlight an eye sees next to no red: what is dim turns blue, as bright as it was. What a lamp lights has less green than red and no more
	// blue than green: that stays, bright or not (a far window is a few dim dots), and so does what is blue already. Brown wood under the moon has
	// little green too, but much blue: it goes grey with a breath of blue, and it never comes out violet, which no moon and no lamp makes. Only a
	// spell does, and the sky (at depth 1): theirs is far stronger, and stays
	float3 Night(float3 colour, float depth)
	{
		float3 c = max(colour, 1e-5);
		float strongest = max(c.x, max(c.y, c.z)), light = Color::RGBToLuminance(colour);
		float lamp = (1 - smoothstep(0.9, 0.97, c.y / c.x)) * (1 - smoothstep(0.8, 1.0, c.z / c.y));
		float brown = 1 - smoothstep(0.76, 0.9, c.y / c.x), land = depth < 1 ? smoothstep(0.4, 0.65, c.y / min(c.x, c.z)) : 0;
		float turns = (1 - smoothstep(0.25, 0.6, strongest)) * smoothstep(0.25, 0.6, c.x / c.z) * (1 - lamp) * lerp(1, 0.35 * land, brown);
		float3 seen = lerp(colour, light * float3(0.53, 1.04, 2.0), 0.6 * LookAirColour.w * turns);

		// (all of it soon after sunset: half way into the night the two lights meet all the same)
		seen.y += max(0, min(seen.x, seen.z) - seen.y) * saturate(3 * LookAirColour.w) * land * (1 - smoothstep(0.45, 0.8, strongest));
		return seen * (light / max(Color::RGBToLuminance(seen), 1e-5));
	}

	// Fire stays orange when it is bright. The game's curve bends red, green and blue each for itself, so whatever is bright goes to white: planks
	// under a brazier end up cream. What has a flame's colour comes out no paler than it went in, only never redder than kEmber (more red or blue
	// is salmon, not fire), and its light is made up for as far as red has room. `light` goes into the curve, `curved` comes out of it; w: how much
	// of a flame it is. Not white, however warm (a candle's cream begins at 0.8), not red or pink, not the hot heart of a fire, and nothing far
	// away: an evening sky and the haze under it have the same colours. Only a fire itself, brighter than any sky, may stand in front of one; and by
	// day only a fire itself is changed, close by, and brighter than pale wood in the noon sun. No depth at all (0, nothing is that near) counts as far
	static const float3 kEmber = float3(1, 0.51, 0.12);
	float4 Flame(float3 light, float3 curved, float depth)
	{
		float red = max(light.x, 1e-4), green = light.y / red;
		float orange = smoothstep(0.2, 0.38, green) * (1 - smoothstep(0.64, 0.82, green)) * (1 - smoothstep(0.7, 1, light.z / max(light.y, 1e-4)));
		float near = depth > 0 ? 1 - saturate((depth - LookFire.y) * LookFire.z) : 0, burns = smoothstep(1.1, 1.6, red);
		float flame = LookFire.x * orange * lerp(max(near, burns), near * smoothstep(1.5, 2.2, red), LookFire.w) * (1 - smoothstep(2, 6, red));

		float3 kept = min(curved, max(curved.x, max(curved.y, curved.z)) * max(light / red, kEmber));
		kept *= clamp(Color::RGBToLuminance(curved) / max(Color::RGBToLuminance(kept), 1e-4), 1, 1.5);
		return float4(lerp(curved, kept, flame), flame);
	}

	// Its soft top, by its strongest colour: cut off at white, red alone would be, and the rest would go yellow
	float3 FlameTop(float3 colour, float flame)
	{
		float strongest = max(colour.x, max(colour.y, colour.z));
		return strongest > 0.75 ? colour * lerp(1, (0.75 + 0.25 * (1 - exp((0.75 - strongest) * 4))) / strongest, flame) : colour;
	}

	bool AirIsOn()
	{
		return LookAirShape.z > 0;
	}

	// How much of a thing the game's own fog hides
	float GameFog(float distance)
	{
		return min(LookFog.w, pow(saturate(distance * LookFog.y - LookFog.x), LookFog.z));
	}

	// `seen` is the thing with the game's own fog of the first LookAirRate.w units over it, `atStart` how much that fog hides there and `here` how
	// much it would at the thing itself; `ray` goes from the camera to it, `beyond` is how far it is past those units. Real distance, not depth:
	// nothing swims as the camera turns, and a wide screen's sides are as hazy as its middle
	float3 Air(float3 seen, float3 ray, float range, float beyond, float atStart, float here, float share = 1)
	{
		float3 look = ray / range;
		float climb = max(look.z * LookAirShape.x, -LookAirShape.y / range);
		float x = climb * beyond;
		float shape = abs(x) < 1e-3 ? 1 - 0.5 * x : (1 - exp(-x)) / x;
		// It gathers: little on the slopes that follow, more and more on each one behind them
		float way = beyond * beyond / (beyond + LookAirDeep.w) * exp(-climb * LookAirRate.w) * shape;
		float3 ours = exp(-LookAirRate.xyz * (way * share));

		// Never clearer than the game's own weather out there: a storm stays a storm. For each part its fog takes in between, the game adds exactly
		// near + (far - near) * (here + atStart - here * atStart), so without any air of ours this is today's picture
		float game = saturate((1 - here) / max(1 - atStart, 1e-3));
		float3 through = min(ours, game);

		// The sun lights the air in front of a thing, most where there is some air and still something to see: full air is the sky's colour
		float g = LookAirShape.w;
		float glow = pow((1 - g) * (1 - g) / (1 + g * g - 2 * g * dot(look, LookSun.xyz)), 1.5);
		float full = (1 - ours.y) * (1 - ours.y);
		float3 theirs = lerp(LookFogNear.xyz, LookFogFar.xyz, here + atStart - here * atStart);
		// Where the game's fog lets nothing through nothing shows, neither a mountain's shape in the colour of the air before it
		float3 air = lerp(theirs, lerp(LookAirDeep.xyz, LookAirColour.xyz, full) + LookGlow.xyz * glow * through, smoothstep(0, 0.4, game));
		return seen * through + air * (1 - ours) + theirs * (ours - through);
	}

	// The mist round far mountains, a see-through thing: `own` is its own light, `fogged` that with the fog of a level look, which is all it has
	float3 Mist(float3 own, float3 fogged, float3 ray)
	{
		float range = length(ray), beyond = range - LookAirRate.w;
		[branch] if (!AirIsOn() || beyond <= 0)
		{
			return fogged;
		}
		float atStart = GameFog(LookAirRate.w);
		float3 seen = lerp(own * (1 + LookMist.z * smoothstep(0, 12000, beyond)), lerp(LookFogNear.xyz, LookFogFar.xyz, atStart), atStart);
		return lerp(fogged, Air(seen, ray, range, beyond, atStart, GameFog(range), LookMist.y), LookMist.x);
	}

#if defined(PSHADER)
	// A fog that hides every mountain hides the foot of the sky as well, or they stand as pale cut-outs before dark storm clouds. It lies low: the
	// higher one looks, the less of it is in the way, but as high as the highest peak near by stands (30 degrees) all of it is. In any weather that hides 8 tenths or less of what is 60,000 units away the sky stays to the
	// bit. For the dome and each layer of clouds alike, so that together they are the sky behind that much fog
	float3 Closed(float3 sky, float3 ray)
	{
		static const float kEngine = 1.0 / 1.2;  // what the game multiplies the weather's colours with, in the sky and over the land
		float closed = AirIsOn() ? smoothstep(0.8, 1, GameFog(60000)) : 0;
		float hidden = GameFog(3000 / pow(max(normalize(ray).z, 0.02), 2.5));  // straight above 3,000 units of it, at a high peak's top 17,000
		return closed > 0 ? lerp(sky, kEngine * Color::Fog(lerp(LookFogNear.xyz, LookFogFar.xyz, hidden)), closed * hidden) : sky;
	}
#endif

	// The game's tile holds 0 to 63 of 255 in an order that spreads evenly; half a step up and half a step down of a picture of 8 bits, as
	// bright as the day makes it (1.5 times and a little less)
	static const float kTileMean = 31.5 / 255;
	static const float kDitherMean = 10 * (kTileMean * 0.03125 - 0.0078125);
	float Dither(float tile)
	{
		return (tile * 255 / 63 - 0.5) * 0.0032;
	}

	// Shade at the foot of the grass, where the blades beside it stand in the light and in the sky's
	float GrassFoot(float give, float down)
	{
		return 1 - 0.45 * LookParts.w * (1 - smoothstep(0, 0.22, give)) * saturate(down * 2 - 0.2);
	}

	// Dry grass a little deeper and pale plumes calm, not paper: how much of their light they keep. Never another hue, the colour of the grass is
	// its picture's own. Snow on grass and green blades (neither warm) keep all of it
	float Straw(float3 blade)
	{
		float most = max(max(blade.x, blade.y), max(blade.z, 1e-4)), least = min(min(blade.x, blade.y), blade.z);
		float warm = smoothstep(1.03, 1.2, blade.x / max(blade.z, 1e-4)) * smoothstep(0.9, 1.0, blade.x / max(blade.y, 1e-4));
		float pale = smoothstep(0.45, 0.75, most) * smoothstep(0.5, 0.75, least / most);
		// (by night it swallows the moonlight that rock and snow throw back)
		return lerp(1, lerp(lerp(0.95, 0.72, pale), lerp(0.62, 0.45, pale), LookAirColour.w), warm * saturate(LookParts.w));
	}

	// ... and blades in the sun stay under white
	float3 Grass(float3 lit, float3 blade)
	{
		lit *= Straw(blade);
		float strongest = max(max(lit.x, lit.y), max(lit.z, 1e-4));
		float over = max(0, strongest - 0.7) * LookParts.w;
		return lit * (1 - over * (1 - 1 / (1 + over)) / strongest);
	}

	// Where near models have given way to those of the distant views
	float FarAway(float3 fromCamera)
	{
		return smoothstep(7000, 12000, length(fromCamera));
	}

	// Where the flat grass of the distant views can begin: at the edge of the loaded cells, 8,192 units away at the nearest
	float FlatGrass(float3 fromCamera)
	{
		return smoothstep(6000, 8192, length(fromCamera));
	}

	// 1 on a green leaf far away, 0 on bark, rock and everything near: near trees have a shader of their own for this
	float FarLeaf(float3 texel, float3 fromCamera)
	{
		float green = smoothstep(0.86, 0.96, texel.y / max(texel.x, 1e-3)) * smoothstep(1.05, 1.2, texel.y / max(texel.z, 1e-3));
		return LookParts.x * green * FarAway(fromCamera);
	}

	// The sun's light that comes through a leaf, as the game does it for near ones (soft light, strength 5): most where the sun is behind it
	float3 ThroughLeaf(float3 texel, float towardsSun)
	{
		float2 t = float2(saturate((5 + towardsSun) / 6), saturate(towardsSun));
		float2 bent = t * t * (3 - 2 * t);
		return 0.42 * texel * float3(1.08, 1, 0.9) / max(max(texel.x, texel.y), max(texel.z, 1e-3)) * saturate(bent.x - bent.y);
	}

	// How much of the picture's sharpening is left at a depth
	float Sharpness(float depth)
	{
		return LookSharpen.w > 0 ? lerp(1, LookSharpen.z, saturate((depth - LookSharpen.x) * LookSharpen.y)) : 1;
	}
}

#endif  // __LOOK_HLSLI__
