"""What Skyrim's light shafts' volume costs the card (the two compute passes the card's table called "everything else: people and creatures"):
the real shaders, the real sizes of quality 2, a made up land and sky. Offline: no game. python tools/card/shafts.py"""
import sys
import numpy as np
from bench import Bench

W, H, D = 320, 192, 90
NEAR, FAR = 15.0, 353840.0


def scene(b, shadow=8192):
    rng = np.random.default_rng(1); n = shadow // 32
    base = np.kron(rng.random((2, n, n), 'f4'), np.ones((1, 32, 32), 'f4')) * 0.2 + 0.4
    b.texture('shadow', 'array', shadow, shadow, 2, 1, 'r16', np.minimum(base * 65535, 65535))
    b.texture('repartition', '1d', 128, 1, 1, 1, 'r32f', FAR / (FAR - NEAR) * (1 - NEAR / (NEAR + (np.linspace(0, 1, 128) ** 2) * 16000)))
    b.texture('noise', '3d', 64, 64, 64, 1, 'r8', rng.integers(0, 255, (64, 64, 64)))
    b.texture('clouds', 'cube', 256, 256, 6, 1, 'r8', rng.integers(0, 255, (6, 256, 256)))
    b.texture('land', '2d', 2048, 2048, 1, 1, 'rg16', rng.integers(0, 65535, (2048, 2048, 2)))
    for f in ('r16f',):
        b.texture('density', '3d', W, H, D, 1, f)
    b.say('sampler lin linear clamp'); b.say('sampler wrap linear wrap'); b.say('sampler point point clamp')
    f = 1.4; m = np.zeros((4, 4)); m[0, 0] = f / 2.4; m[1, 1] = f; m[2, 2] = FAR / (FAR - NEAR); m[2, 3] = -NEAR * FAR / (FAR - NEAR); m[3, 2] = 1
    turn = np.eye(4); turn[:3, :3] = [[1, 0, 0], [0, 0, 1], [0, 1, 0]]; vp = m @ turn
    light = np.zeros((3, 4, 4), 'f4')                                   # float4x3, column major: the three rows of a projection, each in a register of its own
    for c, size in enumerate((4000.0, 16000.0, 16000.0)):
        light[c, 0] = [1 / size, 0, 0, 0.5]; light[c, 1] = [0, 1 / size, 0, 0.5]; light[c, 2] = [0, 0, -1 / 40000, 0.5]
    b.fill('b0', 'gen', 'PerTechnique', {
        'CameraViewProj': vp, 'CameraViewProjInverse': np.linalg.inv(vp), 'ShadowMapProj': light[:, :3].reshape(-1), 'EndSplitDistances': [0.9965, 0.9990, 0.9990], 'ShadowMapCount': 2.0,
        'EnableShadowCasting': 1.0, 'DirLightDirection': [0.5, 0.5, 0.7], 'TextureDimensions': [float(W), float(H), float(D)], 'WindInput': [3.0, 5.0, 7.0], 'InverseDensityScale': 0.01,
        'PosAdjust': [20000.0, -5000.0, 300.0], 'IterationIndex': 3.0, 'PhaseContribution': 0.5, 'PhaseScattering': 0.6, 'DensityContribution': 0.5})
    b.fill('b1', 'march', 'PerTechnique', {'TextureDimensions': [float(W), float(H), float(D)]})
    b.fill('b5', 'gen', 'SharedData', {'DirLightDirection': [0.5, 0.5, 0.7, 0]})
    b.fill('b6', 'gen', 'FeatureData', {'EnableTerrainShadow': 1, 'Scale': [1e-6, 1e-6, 1.0], 'ZRange': [-20000.0, 40000.0], 'terraOccSettings.Offset': [0.5, 0.5], 'cloudShadowsSettings.Opacity': 0.8})


GEN = dict(t0='shadow', t1='shadow', t2='repartition', t3='noise', t25='clouds', t60='land', u0='density', b0='b0', b5='b5', b6='b6', s0='lin', s1='lin', s2='lin', s3='wrap')

if __name__ == '__main__':
    b = Bench()
    print('instructions:', b.shader('gen', 'ISVolumetricLightingGenerateCS.hlsl', ['TERRAIN_SHADOWS', 'CLOUD_SHADOWS']), b.shader('march', 'ISVolumetricLightingRaymarchCS.hlsl'))
    scene(b)
    b.go('generate', 'gen', W // 32, H // 32, D, **GEN)
    b.go('raymarch', 'march', W // 32, H // 32, 1, u0='density', b0='b1', s0='lin')
    b.say('run 300'); out = b.save('density')
    for k, v in b.run().items():
        print(f'{k}: {v[0]:.3f} ms (least {v[1]:.3f}, nine in ten under {v[2]:.3f})')
    a = out(); print('the volume runs from', a.min(), 'to', a.max(), 'mean of the last slice', a[-1].mean())
