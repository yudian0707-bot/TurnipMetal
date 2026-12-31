# SPDX-License-Identifier: BSD-2-Clause-Patent
"""ir3_nir_opt_batch_tex(): what it moves in front of the branches of a fragment function, and that every pixel stays what it was."""
import random
import re
import struct
import unittest

import air
import lab
import test_stages
from test_stages import R32F, SIZE, Target, corners

TEXTURE = ('ptr addrspace(1) %t', '!"air.texture", !"air.location_index", i32 0, i32 1, !"air.sample"')
POSITION = ('<4 x float> %position', '!"air.position", !"air.center", !"air.no_perspective"')
READ = '{ <4 x float>, i8 } @air.read_texture_2d.v4f32(ptr addrspace(1)'
DECLARATIONS = f'declare {READ}, <2 x i32>, i32, i32)\n'


def chain(steps, body, before=lambda n: '', declarations=''):
    """Reads the texels to the right one by one, each with BEFORE(step) and a branch behind it. In that is BODY(step), of %a<step>, the texel, to %w<step>."""
    lines = ['%fx = extractelement <4 x float> %position, i32 0', '%fy = extractelement <4 x float> %position, i32 1',
             '%x = fptoui float %fx to i32', '%y = fptoui float %fy to i32', 'br label %step0']
    for n in range(steps):
        came = f'[ %v{n - 1}, %step{n - 1} ], [ %w{n - 1}, %then{n - 1} ]'
        lines += [f'step{n}:', f'%v{n} = phi float {came}' if n else '%v0 = phi float [ 0.0, %entry ]',
                  f'%at{n} = insertelement <2 x i32> undef, i32 %x, i32 0', f'%right{n} = add i32 %x, {n}',
                  f'%from{n} = insertelement <2 x i32> undef, i32 %right{n}, i32 0', f'%to{n} = insertelement <2 x i32> %from{n}, i32 %y, i32 1',
                  f'%r{n} = call {READ} %t, <2 x i32> %to{n}, i32 0, i32 1)', f'%c{n} = extractvalue {{ <4 x float>, i8 }} %r{n}, 0',
                  f'%a{n} = extractelement <4 x float> %c{n}, i32 0', *before(n).splitlines(),
                  f'%q{n} = fcmp ogt float %a{n}, 0.5', f'br i1 %q{n}, label %then{n}, label %step{n + 1}',
                  f'then{n}:', *body(n).splitlines(), f'br label %step{n + 1}']
    lines += [f'step{steps}:', f'%v{steps} = phi float [ %v{steps - 1}, %step{steps - 1} ], [ %w{steps - 1}, %then{steps - 1} ]',
              f'%colour = insertelement <4 x float> <float 0.0, float 0.0, float 0.0, float 1.0>, float %v{steps}, i32 0', 'ret <4 x float> %colour']
    return test_stages.fragment('entry:\n' + '\n'.join(lines), [POSITION, TEXTURE], declarations=DECLARATIONS + declarations)


def work(n, to='w'):
    """Enough of it for a chain to be worth a branch around all: thirteen instructions, two of them roots."""
    lines, last = [f'%s{n} = call fast float @air.sqrt.f32(float %a{n})'], f'%s{n}'
    for i in range(5):
        lines += [f'%m{n}.{i} = fmul float {last}, {1.25 + i + n}', f'%n{n}.{i} = fadd float %m{n}.{i}, %fx']
        last = f'%n{n}.{i}'
    return '\n'.join([*lines, f'%u{n} = call fast float @air.sqrt.f32(float {last})', f'%{to}{n} = fadd float %v{n}, %u{n}'])


ROOT = 'declare float @air.sqrt.f32(float)\n'
SAMPLE = '{ <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1)'


class Fetches(unittest.TestCase):
    def code(self, source):
        """The last NIR that the GPU's compiler has, behind the preamble, and the most waves that can run its code at a time."""
        text = test_stages.machine_code(source, 'FRAGMENT')
        nir = text.split('Native code')[0].split('@preamble_end_ir3')[-1]
        return nir, int(re.search(r'(\d+) max_waves', text)[1])

    def in_front(self, source, fetch='txf'):
        """How many fetches there are in front of the first branch."""
        front, *branches = re.split(r'\n[^\n]* if %', self.code(source)[0])
        self.assertTrue(branches)
        return len(re.findall(rf'\){fetch} ', front))

    def assertSamePixels(self, source, bright):
        """BRIGHT: how many of a hundred texels are above the 0.5 that the branches ask for."""
        dice = random.Random(bright)
        shade, header = lab.compile(air.assemble(source), lab.FRAGMENT)
        vertex, vertex_header = lab.compile(air.assemble(corners()), lab.VERTEX, varyings=header.varyings)
        forms = [lab.batched(shade, batch) for batch in (False, True)]
        self.assertNotEqual(*forms)
        heap = lab.Heap()
        texels = heap.texture(1, R32F, 4, SIZE + 8, SIZE)
        lab.upload(texels, b''.join(struct.pack('<f', dice.random() / 2 + (dice.randrange(100) < bright) / 2) for _ in range((SIZE + 8) * SIZE)))
        targets = [Target(heap, (9.0,) * 4) for _ in forms]
        for nir, target in zip(forms, targets):
            records = [lab.record(vertex_header, heap)[0], lab.record(header, heap, textures={0: texels})[0]]
            d = lab.Draw(vertices=3, instances=1, topology=3, width=SIZE, height=SIZE, layers=1, samples=1, depth=-1)
            d.colours[:] = [target.slot] + [-1] * 7
            d.constants[0], d.constants[1] = records[0].address, records[1].address
            lab.gpu().gpu_draw(vertex, len(vertex), nir, len(nir), d)
        before, after = (target.pixels() for target in targets)
        self.assertGreater(len(set(before)), 1)
        self.assertEqual(before, after)

    def test_fetches_go_in_front_of_the_branches(self):
        source = chain(3, work, declarations=ROOT)
        self.assertEqual(3, self.in_front(source))
        self.assertSamePixels(source, 50)

    def test_a_chain_of_branches_gets_one_around_it(self):
        source = chain(5, work, declarations=ROOT)
        indents = [len(line) - len(line.lstrip()) for line in re.findall(r'info: ( *if %)', self.code(source)[0])]
        self.assertEqual([False] + [True] * 5, [n > indents[0] for n in indents])
        for bright in (2, 50, 99):
            self.assertSamePixels(source, bright)

    def test_no_fetch_passes_a_discard_or_a_barrier(self):
        for stop, declaration in (('call void @air.discard_fragment()', 'declare void @air.discard_fragment()\n'),
                                  ('call void @air.atomic.fence(i32 1, i32 4, i32 2)', 'declare void @air.atomic.fence(i32, i32, i32)\n')):
            source = chain(4, lambda n: work(n) + ('\n' + stop if n == 1 else ''), declarations=ROOT + declaration)
            self.assertEqual(2, self.in_front(source), stop)
            self.assertSamePixels(source, 50)

    def test_a_sample_that_picks_its_own_level_stays(self):
        """Its neighbours have to be where it is, for how far apart they are tells the level."""
        sample = lambda n: f'''%e{n} = fmul float %fx, {n}.5
%g{n} = insertelement <2 x float> undef, float %e{n}, i32 0
%h{n} = insertelement <2 x float> %g{n}, float %fy, i32 1
%i{n} = call {SAMPLE} %t, ptr addrspace(2) @s, <2 x float> %h{n}, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.0, float 0.0, i32 0)
%j{n} = extractvalue {{ <4 x float>, i8 }} %i{n}, 0
%l{n} = extractelement <4 x float> %j{n}, i32 0'''
        body = lambda n: f'{work(n, "o")}\n%w{n} = fadd float %o{n}, %l{n}'
        source = chain(3, body, sample, ROOT + f'''
@s = internal addrspace(2) constant i64 {1 | 1 << 3 | 1 << 6}
declare {SAMPLE}, ptr addrspace(2), <2 x float>, i1, <2 x i32>, i1, float, float, i32)
!air.sampler_states = !{{!9}}
!9 = !{{!"air.sampler_state", ptr addrspace(2) @s}}
''')
        self.assertEqual((3, 1), (self.in_front(source), self.in_front(source, 'tex')))

    def test_what_moves_along_leaves_room_for_every_wave(self):
        """Twelve values in front of each branch, which it alone uses, would all be alive at once in front of the first."""
        values = lambda n: '\n'.join(f'%k{n}.{i} = fmul float %a{n}, {n}{i:02}.5' for i in range(1, 13))
        body = lambda n: '\n'.join([work(n, 'o'), f'%z{n}.0 = fadd float %o{n}, 0.0', *(f'%z{n}.{i} = fmul float %z{n}.{i - 1}, %k{n}.{i}' for i in range(1, 13)),
                                    f'%w{n} = fadd float %z{n}.12, %u{n}'])
        for steps in (3, 5):
            source = chain(steps, body, values, ROOT)
            self.assertEqual((steps, 16), (self.in_front(source), self.code(source)[1]))
            self.assertSamePixels(source, 50)
