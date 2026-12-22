// SynthyBoy - measured phase draws for detached classic wavetable notes.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstdint>

namespace synthyboy::synth::classicwt
{
// The observed opening phase sequences diverge on a held legato transition
// and on a retrigger while the preceding release still sounds.
enum class Opening : uint8_t { unknown, detached, legato, tail, legatoThenTail, doubleLegato, polyOverlap };

// Hyper/Dimension and active Random/Free LFOs share the same PRNG at preset initialization,
// shifting the start cursor used by Osc0/Osc1 RandomPhase before Note 0 arrives.
// Other FX unit types (Chorus, EQ, Delay, Conv, Reverb, Filter, Comp, Dist, Flanger, Bode, Utils) advance the cursor by 0.
// A generated noise source (also a disabled one) draws from the same stream at every note start, so the draws of the later notes sit further on in it:
// noiseGen is a note that starts with no key held, noiseGenHeld1 .. noiseGenHeld3 one that starts while 1 .. 3 keys are held (polyphonic; a released note whose tail still sounds is not held).
enum class PrngProfile : uint8_t { standard = 0, hyperFree = 1, hyperRandomSh = 2, hyperFreePolyOverlap = 3, hyperRandomShPolyOverlap = 4, hyperFreePolyHeld = 5,
                                   noiseGen = 6, noiseGenHeld1 = 7,
                                   monoLfo0 = 8 /* .. monoLfo8 = 16: a monophonic note, by the number of modulation LFOs in use */,
                                   noiseGenHeld2 = 17, noiseGenHeld3 = 18 };
inline constexpr int kMonoLfoProfiles = 9;

// The history of the starts of a polyphonic note stream: every start appends one base 3 digit, the kind of the start (the previous voice was gone, was in its release
// tail, or was still held), to a code that begins with 1. The start draws of the reference are a function of this history (a start over a tail or a held key moves the
// shared stream differently from a detached one); `historyDraws` holds the rows measured per history. 0 = not tracked (a clip recall), and a code past 14 digits is dropped.
inline constexpr uint32_t kHistoryStart = 1;
enum StartKind : int { kStartDetached = 0, kStartTail = 1, kStartHeld = 2 };
inline uint32_t historyAppend (uint32_t history, int kind) noexcept
{
    return (history == 0 || history >= 1594323u) ? 0u : history * 3u + static_cast<uint32_t> (kind);
}

struct OpeningState
{
    Opening sequence = Opening::detached;

    void legato (uint32_t serial) noexcept
    {
        if (serial == 1 && sequence == Opening::detached)
            sequence = Opening::legato;
        else if (serial == 2 && sequence == Opening::legato)
            sequence = Opening::doubleLegato;
        else
            sequence = Opening::unknown;
    }

    Opening start (uint32_t serial, bool mono, bool sounding, bool recalled) noexcept
    {
        if (recalled)
            sequence = Opening::unknown;
        else if (sounding && !mono)
            sequence = (serial == 1 && sequence == Opening::detached) ? Opening::polyOverlap : Opening::unknown;
        else if (sounding)
        {
            if (serial == 1 && sequence == Opening::detached)
                sequence = Opening::tail;
            else if (serial == 2 && sequence == Opening::legato)
                sequence = Opening::legatoThenTail;
            else
                sequence = Opening::unknown;
        }
        // A connected start keeps its existing oscillator phase. The selected
        // sequence is used when the next fresh start follows silence.
        return sounding ? Opening::unknown : sequence;
    }
};

// Turns in Q0.16, by oscillator, detached note after the first, and detune rank.
// The first rank is shared across oscillators.
inline constexpr int kDetachedOpeningNotes = 16;
inline constexpr uint16_t kDetachedOpening[3][kDetachedOpeningNotes - 1][16] = {
    {
        { 58950, 11999, 60117, 57344, 43370, 5848, 5709, 47263, 44721, 49692, 17737, 25805, 18474, 32193, 51160, 20409 },
        { 46513, 49760, 29836, 15106, 64816, 64105, 30231, 33707, 44756, 3422, 63011, 35674, 48340, 46546, 13420, 25060 },
        { 52860, 25788, 28391, 64391, 45707, 55442, 43903, 50311, 44056, 28190, 9690, 36361, 39348, 9329, 37520, 19441 },
        { 8563, 36609, 47673, 37249, 224, 30900, 9599, 42507, 47206, 91, 63093, 17464, 60072, 41972, 1573, 1294 },
        { 49649, 16988, 64045, 15922, 31123, 50888, 41691, 4176, 40251, 65313, 10774, 7850, 21491, 58912, 4634, 64400 },
        { 12706, 27435, 49696, 10418, 52755, 53363, 55121, 4789, 49856, 25892, 49857, 37446, 21720, 28778, 12823, 3657 },
        { 21172, 55446, 7891, 4505, 18473, 6240, 20319, 25310, 48571, 24849, 44757, 38754, 2249, 65486, 24968, 52820 },
        { 28937, 35726, 43124, 58279, 24969, 64136, 43136, 58130, 18316, 37138, 60843, 13950, 37403, 62971, 30751, 19086 },
        { 64625, 32338, 41797, 51034, 17840, 44129, 28462, 52949, 48770, 21322, 52845, 10240, 7682, 26735, 29169, 43670 },
        { 24382, 64229, 61505, 51277, 42785, 64267, 38405, 25624, 11856, 6045, 22049, 2427, 13849, 9661, 54420, 22404 },
        { 14819, 42975, 59563, 40899, 11199, 1462, 25517, 506, 32803, 34715, 13450, 2764, 43683, 37966, 65277, 41435 },
        { 20679, 8625, 42501, 55760, 14785, 199, 62198, 52014, 10394, 33906, 26535, 59832, 869, 2221, 55922, 47306 },
        { 36878, 44173, 48098, 9054, 22843, 42844, 36042, 46486, 27375, 49998, 27832, 28687, 61032, 20566, 48726, 60998 },
        { 20178, 39269, 43429, 58270, 22659, 52292, 45914, 6601, 11049, 44222, 5977, 26469, 40349, 51266, 15818, 64001 },
        { 44367, 15943, 15516, 23967, 15266, 12593, 52982, 14200, 36108, 1137, 56359, 32866, 31957, 53145, 39672, 39190 },
    },
    {
        { 58950, 59535, 8236, 39401, 15825, 57245, 22313, 34225, 14364, 19957, 20879, 43636, 40997, 24962, 11721, 43962 },
        { 46513, 16777, 9904, 1204, 29253, 55603, 28635, 24768, 19743, 1809, 6545, 36401, 34088, 39457, 56548, 32825 },
        { 52860, 15549, 47942, 15422, 30981, 61287, 1340, 12437, 50045, 43107, 44061, 16265, 55366, 54449, 40756, 4240 },
        { 8563, 60310, 24402, 33565, 34307, 41054, 21040, 34164, 7982, 50556, 755, 62407, 11785, 32329, 63923, 13353 },
        { 49649, 15049, 265, 41080, 46654, 29786, 31058, 41815, 17801, 53560, 59193, 188, 25883, 58969, 53832, 6327 },
        { 12706, 11480, 29508, 13078, 23962, 47544, 64431, 42009, 40510, 15793, 16555, 25347, 36007, 55140, 62678, 25285 },
        { 21172, 14597, 34328, 105, 40126, 23482, 45280, 8817, 63427, 53828, 35484, 11371, 43980, 360, 42048, 48091 },
        { 28937, 36380, 49079, 30465, 62030, 23016, 24492, 6582, 37708, 4154, 30625, 20953, 35294, 14205, 11630, 51692 },
        { 64625, 11449, 33922, 32661, 58849, 27338, 48522, 6503, 8051, 9914, 24037, 24726, 19578, 57969, 1912, 32841 },
        { 24382, 41496, 44189, 32530, 3614, 46194, 8183, 44069, 54472, 17729, 54490, 28498, 3544, 33176, 59685, 52893 },
        { 14819, 31929, 39355, 25292, 28271, 36214, 21406, 39961, 63928, 61368, 8581, 32186, 47486, 53206, 37606, 48897 },
        { 20679, 13702, 64364, 34666, 62281, 58601, 52590, 49011, 25912, 11067, 61129, 21627, 50970, 27853, 834, 13908 },
        { 36878, 3058, 5667, 19411, 30325, 47509, 59159, 30878, 9714, 10324, 24442, 28933, 3396, 17626, 34595, 6858 },
        { 20178, 23517, 44907, 2539, 48878, 35561, 38357, 36841, 20783, 42557, 19045, 4014, 55492, 10559, 28913, 10273 },
        { 44367, 8446, 55671, 62967, 28029, 5599, 52663, 50198, 64471, 34766, 20699, 40726, 46075, 6425, 46580, 20854 },
    },
    {
        { 58950, 10717, 10279, 30915, 17568, 39961, 52266, 58833, 4546, 59061, 39242, 6931, 15721, 50745, 13858, 41405 },
        { 46513, 15980, 49219, 62523, 39480, 48684, 4246, 11286, 54396, 20035, 18262, 19192, 47052, 7377, 686, 14254 },
        { 52860, 10602, 35516, 38179, 589, 40535, 52135, 33962, 40809, 57420, 37976, 15380, 47611, 55426, 21611, 50988 },
        { 8563, 47673, 57120, 39422, 64961, 65504, 61399, 10845, 64907, 37991, 45260, 59363, 26079, 12750, 46788, 59949 },
        { 49649, 25527, 24938, 50318, 3093, 50491, 27430, 51275, 35440, 35792, 51465, 43307, 46195, 24039, 17468, 50958 },
        { 12706, 45233, 49990, 1110, 64288, 47314, 14632, 30748, 57060, 10445, 53974, 13439, 39198, 48405, 53509, 40157 },
        { 21172, 7317, 52887, 35145, 16469, 2571, 1791, 65063, 36904, 41244, 2493, 47719, 55012, 54545, 57427, 10287 },
        { 28937, 38649, 2173, 62904, 53919, 37805, 50622, 18912, 36587, 25505, 10328, 1829, 27388, 26305, 42041, 8949 },
        { 64625, 15091, 48315, 52985, 64914, 17856, 31667, 5495, 61355, 18242, 9286, 32746, 46914, 1494, 4218, 13471 },
        { 24382, 39542, 40523, 59230, 32557, 42197, 17849, 51942, 35586, 59766, 56153, 39423, 51165, 52674, 300, 8798 },
        { 14819, 4797, 64229, 7677, 8530, 5073, 860, 41665, 32620, 6884, 18515, 32192, 4601, 38554, 43571, 4309 },
        { 20679, 38115, 57416, 58928, 11216, 27609, 39712, 50867, 37141, 11332, 47532, 13267, 43102, 45598, 41952, 24616 },
        { 36878, 30736, 44122, 53669, 19718, 19253, 58543, 64144, 52181, 14913, 3799, 13055, 42759, 57810, 42203, 62289 },
        { 20178, 59224, 36014, 20247, 46751, 49650, 36685, 32971, 51322, 9925, 51498, 62171, 4313, 33273, 47114, 54067 },
        { 44367, 55619, 63406, 48106, 16203, 44487, 40332, 357, 17201, 16612, 14259, 33132, 62010, 45830, 44059, 9858 },
    },
};
// Turns in Q0.16, by opening, oscillator, detached restart and detune rank.
// The three opening histories are legato, tail, and legato followed by tail.
inline constexpr int kReopenedNotes = 12;
inline constexpr uint16_t kReopened[3][3][kReopenedNotes][16] = {
    {
        {
            { 3850, 5848, 5709, 47264, 44721, 49692, 17737, 25805, 18474, 32193, 51160, 20409, 36566, 6115, 59100, 41412 },
            { 45164, 64105, 30231, 33706, 44756, 3421, 63011, 35674, 48340, 46546, 13421, 25060, 48782, 24654, 28218, 63134 },
            { 61049, 55442, 43904, 50311, 44056, 28190, 9689, 36361, 39348, 9329, 37520, 19441, 33005, 431, 63695, 61594 },
            { 15049, 30900, 9599, 42507, 47206, 91, 63092, 17464, 60072, 41972, 1573, 1294, 6213, 2191, 18108, 3991 },
            { 52688, 50888, 41691, 4176, 40250, 65313, 10774, 7850, 21491, 58912, 4634, 64400, 57564, 24, 48763, 53692 },
            { 14921, 53364, 55121, 4789, 49856, 25892, 49857, 37446, 21720, 28778, 12822, 3657, 24379, 10379, 23898, 5377 },
            { 62218, 6240, 20319, 25310, 48572, 24849, 44756, 38754, 2249, 65487, 24968, 52820, 57921, 23585, 26986, 19088 },
            { 48871, 64136, 43136, 58129, 18316, 37137, 60843, 13950, 37404, 62971, 30751, 19086, 13619, 47088, 47884, 58278 },
            { 46699, 44129, 28463, 52949, 48770, 21322, 52844, 10241, 7682, 26735, 29169, 43670, 57843, 43659, 24583, 43312 },
            { 169, 64267, 38406, 25624, 11856, 6045, 22049, 2427, 13849, 9661, 54420, 22404, 45125, 40918, 55283, 34801 },
            { 42926, 1462, 25517, 506, 32803, 34715, 13450, 2764, 43683, 37966, 65277, 41435, 3866, 11415, 21290, 6589 },
            { 39685, 199, 62198, 52014, 10394, 33906, 26535, 59832, 869, 2221, 55922, 47307, 15635, 28241, 7323, 33219 },
        },
        {
            { 3850, 57244, 22313, 34225, 14364, 19957, 20878, 43636, 40997, 24962, 11721, 43962, 24012, 56106, 62197, 43314 },
            { 45164, 55603, 28635, 24768, 19743, 1809, 6545, 36401, 34088, 39457, 56548, 32825, 27624, 59956, 59227, 8310 },
            { 61049, 61287, 1339, 12437, 50045, 43107, 44061, 16265, 55366, 54449, 40756, 4240, 48086, 2680, 59718, 6481 },
            { 15049, 41054, 21040, 34164, 7982, 50556, 755, 62407, 11785, 32330, 63923, 13353, 15754, 18137, 13113, 57012 },
            { 52688, 29786, 31058, 41815, 17801, 53560, 59193, 188, 25883, 58969, 53832, 6327, 44954, 21687, 50091, 55339 },
            { 14921, 47544, 64431, 42009, 40510, 15793, 16554, 25346, 36007, 55141, 62679, 25286, 61725, 54037, 45841, 5542 },
            { 62218, 23482, 45280, 8817, 63427, 53828, 35485, 11371, 43980, 360, 42049, 48091, 14288, 56637, 17070, 59953 },
            { 48871, 23016, 24493, 6582, 37708, 4154, 30625, 20953, 35293, 14204, 11630, 51693, 61408, 37099, 28444, 56492 },
            { 46700, 27338, 48522, 6503, 8051, 9914, 24037, 24726, 19578, 57969, 1912, 32841, 33192, 362, 58798, 10312 },
            { 169, 46194, 8183, 44069, 54472, 17729, 54490, 28498, 3544, 33176, 59685, 52893, 47598, 6163, 15108, 50579 },
            { 42926, 36214, 21407, 39961, 63928, 61368, 8581, 32186, 47487, 53206, 37607, 48897, 21496, 50613, 23285, 21579 },
            { 39685, 58601, 52590, 49011, 25912, 11067, 61129, 21627, 50970, 27853, 835, 13908, 57102, 5472, 34249, 62964 },
        },
        {
            { 3850, 39961, 52266, 58833, 4546, 59061, 39242, 6931, 15722, 50745, 13858, 41405, 30811, 5460, 39442, 15762 },
            { 45164, 48684, 4246, 11286, 54396, 20035, 18261, 19192, 47052, 7377, 686, 14254, 9471, 30813, 25895, 64031 },
            { 61049, 40535, 52135, 33962, 40809, 57420, 37976, 15380, 47610, 55426, 21611, 50988, 54689, 2690, 53281, 19653 },
            { 15049, 65504, 61399, 10845, 64906, 37991, 45260, 59363, 26079, 12750, 46788, 59949, 3488, 9214, 53956, 13143 },
            { 52688, 50491, 27430, 51275, 35439, 35792, 51465, 43307, 46195, 24039, 17468, 50958, 36065, 65026, 17347, 13140 },
            { 14921, 47314, 14632, 30748, 57061, 10445, 53974, 13439, 39198, 48405, 53509, 40157, 1264, 12331, 8157, 62966 },
            { 62219, 2571, 1791, 65063, 36904, 41244, 2493, 47719, 55012, 54544, 57427, 10287, 5224, 16010, 30148, 21207 },
            { 48871, 37805, 50622, 18913, 36587, 25504, 10328, 1829, 27388, 26305, 42041, 8950, 13419, 40290, 37995, 59853 },
            { 46699, 17856, 31667, 5495, 61355, 18242, 9286, 32746, 46914, 1495, 4219, 13472, 30496, 55479, 18865, 14238 },
            { 169, 42197, 17849, 51941, 35586, 59766, 56153, 39423, 51165, 52674, 300, 8798, 23785, 21645, 27367, 15340 },
            { 42926, 5073, 860, 41665, 32620, 6884, 18515, 32193, 4601, 38554, 43572, 4309, 24039, 602, 24922, 40082 },
            { 39685, 27609, 39712, 50867, 37141, 11332, 47532, 13266, 43102, 45599, 41952, 24616, 3885, 23801, 29678, 47347 },
        },
    },
    {
        {
            { 63343, 24962, 11721, 43962, 24012, 56107, 62198, 43314, 48910, 21982, 2044, 14002, 44475, 17120, 10510, 13308 },
            { 38847, 39457, 56547, 32825, 27624, 59956, 59227, 8311, 3281, 61763, 5766, 53967, 46512, 24081, 35246, 56651 },
            { 47873, 54449, 40756, 4240, 48086, 2680, 59718, 6481, 64216, 5324, 39628, 56908, 44477, 26607, 55863, 57550 },
            { 44103, 32329, 63923, 13353, 15754, 18137, 13113, 57012, 62541, 49383, 42126, 47566, 48810, 4752, 62105, 52510 },
            { 29839, 58969, 53832, 6327, 44954, 21687, 50090, 55340, 1154, 21675, 18376, 53398, 27792, 29230, 26670, 375 },
            { 2090, 55140, 62679, 25286, 61725, 54037, 45840, 5543, 61949, 36186, 49435, 63074, 37455, 42748, 35626, 9468 },
            { 35698, 360, 42048, 48092, 14288, 56637, 17070, 59954, 17122, 54731, 5243, 7491, 21799, 62925, 29584, 3327 },
            { 46673, 14204, 11630, 51693, 61408, 37099, 28444, 56492, 16890, 27050, 24461, 35398, 62863, 50608, 39893, 44782 },
            { 29641, 57968, 1912, 32841, 33192, 363, 58798, 10312, 22859, 6016, 59113, 36749, 57439, 51353, 25485, 49230 },
            { 44706, 33176, 59685, 52893, 47598, 6163, 15109, 50579, 61518, 54782, 1900, 58752, 3370, 62452, 19564, 48411 },
            { 62564, 53206, 37607, 48897, 21497, 50613, 23285, 21579, 62266, 28091, 7162, 63548, 9592, 28212, 27364, 63030 },
            { 44118, 27852, 834, 13908, 57102, 5472, 34249, 62964, 41248, 5552, 12725, 49451, 12004, 6235, 25331, 30856 },
        },
        {
            { 63343, 50745, 13858, 41405, 30811, 5460, 39442, 15763, 39665, 1736, 8947, 29707, 52688, 39670, 26592, 52329 },
            { 38847, 7377, 686, 14253, 9471, 30813, 25896, 64032, 10880, 56788, 29824, 51336, 45738, 28712, 16725, 50463 },
            { 47872, 55427, 21611, 50987, 54690, 2690, 53281, 19654, 64832, 65280, 25682, 36541, 10390, 26671, 47263, 62186 },
            { 44103, 12749, 46788, 59949, 3489, 9214, 53956, 13143, 11527, 4917, 49816, 806, 26770, 41101, 29224, 19987 },
            { 29839, 24039, 17468, 50958, 36065, 65026, 17347, 13140, 65141, 3179, 18941, 16867, 36238, 54845, 7939, 6318 },
            { 2090, 48405, 53508, 40157, 1264, 12332, 8157, 62966, 10101, 52239, 51709, 63322, 60895, 29781, 43049, 56247 },
            { 35698, 54544, 57426, 10288, 5224, 16010, 30149, 21207, 37797, 347, 13886, 13512, 32359, 47087, 6800, 18692 },
            { 46673, 26304, 42040, 8949, 13419, 40290, 37996, 59853, 41333, 3826, 59603, 12823, 5425, 65085, 18352, 57652 },
            { 29641, 1495, 4218, 13471, 30497, 55480, 18865, 14239, 14418, 23063, 12322, 21156, 9122, 40415, 4219, 17605 },
            { 44706, 52673, 300, 8798, 23786, 21645, 27366, 15340, 45902, 2652, 25461, 52577, 14978, 12578, 56683, 29453 },
            { 62564, 38553, 43572, 4310, 24040, 601, 24921, 40082, 39858, 24179, 21367, 61766, 4524, 39404, 9611, 52077 },
            { 44119, 45598, 41952, 24617, 3885, 23800, 29678, 47348, 34785, 64393, 55003, 58766, 14894, 19003, 28820, 10585 },
        },
        {
            { 63343, 51990, 50680, 41141, 11939, 24866, 34469, 26159, 61614, 50433, 3735, 60483, 56464, 4433, 62033, 4088 },
            { 38847, 9152, 45204, 4867, 11681, 54970, 5506, 53221, 16140, 49489, 25037, 16563, 54231, 19611, 6590, 5822 },
            { 47872, 4849, 16866, 64994, 23184, 9460, 43808, 48084, 3245, 64755, 17985, 16157, 47170, 42342, 59061, 32360 },
            { 44103, 8363, 8687, 37560, 10512, 53462, 26401, 14967, 49341, 21815, 39368, 15267, 53431, 35275, 42684, 26298 },
            { 29839, 2613, 35963, 46206, 42732, 24198, 65118, 54127, 2631, 43453, 54815, 48452, 25528, 50315, 35388, 4969 },
            { 2090, 19110, 50494, 41062, 18673, 58611, 16214, 46112, 59163, 41632, 47535, 16601, 21444, 48951, 8126, 46992 },
            { 35698, 29870, 17971, 59309, 47141, 31808, 58268, 28212, 45381, 35574, 16508, 32614, 51759, 21210, 30080, 29446 },
            { 46673, 48918, 36623, 41843, 47166, 57195, 54027, 48613, 15821, 35505, 55775, 19372, 16832, 38825, 48023, 42405 },
            { 29642, 9064, 31694, 58091, 64989, 34213, 52098, 52410, 49518, 18497, 7652, 22878, 26357, 34471, 36174, 21370 },
            { 44706, 865, 11812, 62758, 52563, 55541, 48535, 14567, 64265, 23570, 59268, 45175, 60738, 11409, 4999, 55716 },
            { 62564, 36514, 45713, 37739, 63754, 58857, 47707, 39241, 37865, 42472, 17560, 40658, 59144, 17983, 63962, 23433 },
            { 44118, 27656, 14291, 50181, 63520, 24820, 28431, 5567, 37308, 20836, 23200, 10908, 34093, 3486, 14611, 60034 },
        },
    },
    {
        {
            { 54815, 56106, 62197, 43314, 48910, 21983, 2044, 14002, 44475, 17120, 10510, 13308, 34809, 55221, 1728, 37634 },
            { 9482, 59956, 59227, 8310, 3281, 61764, 5766, 53966, 46513, 24081, 35246, 56651, 54593, 25729, 43808, 50010 },
            { 42177, 2680, 59718, 6481, 64215, 5324, 39629, 56908, 44477, 26607, 55863, 57550, 47377, 47665, 25172, 36408 },
            { 25760, 18136, 13113, 57012, 62541, 49383, 42127, 47566, 48810, 4753, 62105, 52510, 31850, 25805, 24782, 57827 },
            { 43096, 21687, 50090, 55339, 1154, 21675, 18376, 53399, 27792, 29230, 26670, 374, 26923, 23680, 64046, 9885 },
            { 18269, 54037, 45841, 5542, 61948, 36186, 49436, 63074, 37455, 42749, 35626, 9468, 12613, 45469, 26188, 61174 },
            { 41187, 56637, 17070, 59953, 17122, 54731, 5243, 7491, 21799, 62924, 29584, 3327, 55466, 11026, 61653, 35758 },
            { 49378, 37099, 28444, 56492, 16891, 27050, 24461, 35398, 62863, 50608, 39892, 44782, 49948, 47599, 44685, 13647 },
            { 64310, 362, 58798, 10312, 22858, 6016, 59114, 36750, 57439, 51354, 25485, 49230, 55137, 56208, 635, 23572 },
            { 35701, 6163, 15108, 50579, 61518, 54782, 1900, 58752, 3370, 62452, 19564, 48411, 35248, 29266, 33020, 30881 },
            { 5532, 50613, 23285, 21579, 62267, 28091, 7162, 63548, 9592, 28212, 27364, 63030, 62494, 29231, 58111, 3342 },
            { 2305, 5472, 34249, 62964, 41248, 5551, 12726, 49451, 12004, 6235, 25331, 30856, 16429, 22114, 19758, 4614 },
        },
        {
            { 54815, 5460, 39442, 15762, 39665, 1735, 8948, 29708, 52688, 39670, 26592, 52329, 47667, 6078, 49894, 52134 },
            { 9482, 30812, 25895, 64032, 10880, 56789, 29824, 51336, 45739, 28712, 16725, 50463, 29015, 35517, 9560, 21585 },
            { 42177, 2690, 53281, 19653, 64832, 65280, 25683, 36541, 10390, 26671, 47263, 62186, 46356, 15892, 21922, 65184 },
            { 25760, 9214, 53956, 13143, 11526, 4917, 49817, 806, 26770, 41101, 29224, 19987, 16789, 48270, 4548, 12372 },
            { 43096, 65026, 17347, 13140, 65141, 3179, 18941, 16867, 36239, 54845, 7939, 6318, 15847, 16831, 5063, 12088 },
            { 18269, 12331, 8157, 62966, 10101, 52239, 51709, 63322, 60895, 29781, 43049, 56247, 55627, 1587, 46213, 26677 },
            { 41187, 16010, 30148, 21206, 37796, 347, 13886, 13512, 32359, 47087, 6800, 18691, 56067, 228, 29426, 51318 },
            { 49378, 40290, 37996, 59853, 41332, 3826, 59603, 12823, 5425, 65085, 18352, 57652, 2225, 3817, 46296, 29433 },
            { 64310, 55479, 18865, 14239, 14418, 23063, 12322, 21156, 9122, 40415, 4219, 17604, 27517, 42623, 62603, 65300 },
            { 35701, 21645, 27366, 15340, 45902, 2653, 25462, 52577, 14978, 12578, 56682, 29453, 37586, 20715, 4684, 44905 },
            { 5532, 601, 24922, 40082, 39858, 24179, 21368, 61767, 4524, 39403, 9611, 52077, 32555, 59354, 44523, 35859 },
            { 2305, 23800, 29678, 47347, 34785, 64394, 55003, 58766, 14894, 19003, 28821, 10585, 65097, 41401, 65164, 12534 },
        },
        {
            { 54815, 24866, 34469, 26158, 61615, 50433, 3735, 60483, 56464, 4433, 62033, 4088, 49623, 56413, 16876, 49730 },
            { 9483, 54970, 5506, 53221, 16140, 49489, 25037, 16564, 54231, 19611, 6590, 5822, 6118, 33425, 15608, 14868 },
            { 42177, 9459, 43807, 48084, 3245, 64755, 17985, 16157, 47170, 42343, 59061, 32360, 12965, 1425, 22105, 38538 },
            { 25760, 53462, 26401, 14967, 49341, 21815, 39368, 15266, 53432, 35276, 42684, 26297, 16325, 28054, 65493, 18439 },
            { 43096, 24198, 65117, 54127, 2630, 43453, 54815, 48452, 25528, 50315, 35389, 4969, 19595, 40163, 45216, 50748 },
            { 18270, 58610, 16213, 46112, 59163, 41632, 47536, 16601, 21445, 48951, 8126, 46992, 9647, 29975, 25296, 9569 },
            { 41187, 31807, 58267, 28212, 45381, 35574, 16509, 32615, 51759, 21210, 30080, 29446, 5422, 28323, 33736, 35027 },
            { 49378, 57194, 54027, 48613, 15821, 35505, 55776, 19372, 16833, 38826, 48023, 42405, 55670, 49210, 17914, 36163 },
            { 64310, 34213, 52098, 52409, 49518, 18498, 7652, 22878, 26358, 34472, 36174, 21370, 8716, 13756, 60638, 34893 },
            { 35702, 55541, 48535, 14567, 64265, 23569, 59269, 45175, 60738, 11410, 5000, 55716, 51327, 29640, 9051, 33970 },
            { 5532, 58856, 47707, 39242, 37865, 42472, 17560, 40658, 59144, 17983, 63962, 23433, 57063, 65349, 639, 65470 },
            { 2305, 24819, 28431, 5567, 37308, 20836, 23201, 10908, 34093, 3486, 14611, 60034, 53431, 45013, 54890, 65535 },
        },
    },
};

// Extra measured Osc 0 turns for detached serials 16..18, two-legato openings (serial 3..6),
// and polyphonic overlap openings (serial 2..5).
inline constexpr uint16_t kExtraDetached0[3][16] = {
    { 59267, 42542, 27420, 23536, 28944, 36584, 43116, 61740, 4470, 38824, 33854, 62944, 17195, 62766, 40828, 12781 },
    { 43199, 23364, 17974, 50843, 40833, 45242, 16210, 42190, 29687, 34630, 15741, 10797, 38177, 20105, 41013, 5031 },
    { 62499, 27489, 6113, 11477, 18900, 1020, 46079, 25079, 58753, 10110, 39033, 51409, 38132, 33393, 48308, 23084 },
};
inline constexpr uint16_t kDoubleLegato0[4][16] = {
    { 1340, 49692, 17738, 25805, 18474, 32193, 51160, 20409, 36567, 6115, 59100, 41413, 13166, 46573, 56072, 58798 },
    { 13939, 3421, 63010, 35675, 48340, 46546, 13421, 25060, 48782, 24654, 28218, 63135, 5983, 12820, 11853, 25812 },
    { 54129, 28190, 9690, 36360, 39349, 9329, 37520, 19441, 33005, 432, 63695, 61594, 25869, 3429, 26323, 46045 },
    { 47184, 90, 63092, 17464, 60072, 41972, 1573, 1294, 6213, 2192, 18107, 3990, 50165, 45775, 55382, 57907 },
};
inline constexpr uint16_t kPolyOverlap0[4][16] = {
    { 45306, 15106, 64817, 64105, 30232, 33707, 44757, 3421, 63009, 35674, 48340, 46545, 13420, 25061, 48783, 24654 },
    { 57980, 64391, 45708, 55442, 43903, 50311, 44057, 28190, 9689, 36360, 39348, 9330, 37520, 19440, 33005, 432 },
    { 11147, 37249, 224, 30900, 9600, 42507, 47206, 91, 63092, 17464, 60072, 41971, 1573, 1295, 6213, 2191 },
    { 27406, 15922, 31123, 50889, 41691, 4176, 40251, 65314, 10775, 7849, 21490, 58913, 4634, 64399, 57564, 24 },
};

inline const uint16_t* openingDraws (Opening opening, int osc, uint32_t serial) noexcept
{
    if (opening == Opening::detached)
    {
        if (serial > 0 && serial < kDetachedOpeningNotes)
            return kDetachedOpening[osc][serial - 1];
        if (osc == 0 && serial >= kDetachedOpeningNotes && serial < kDetachedOpeningNotes + 3)
            return kExtraDetached0[serial - kDetachedOpeningNotes];
        return nullptr;
    }
    if (opening == Opening::doubleLegato)
        return (osc == 0 && serial >= 3 && serial <= 6) ? kDoubleLegato0[serial - 3] : nullptr;
    if (opening == Opening::polyOverlap)
        return (osc == 0 && serial >= 2 && serial <= 5) ? kPolyOverlap0[serial - 2] : nullptr;
    if (opening == Opening::unknown)
        return nullptr;
    const int first = opening == Opening::legatoThenTail ? 3 : 2;
    const uint32_t index = serial - first;
    const auto history = static_cast<unsigned> (opening) - static_cast<unsigned> (Opening::legato);
    return index < kReopenedNotes ? kReopened[history][osc][index] : nullptr;
}

// Measured rank-ordered Q0.16 turns for presets with 1 init-time FXHyperD instance (rank 0 shared across U=1 and U=2).
inline constexpr uint16_t kHyperFreeU2[5][2] = {
    { 25867, 27824 }, // serial 0 detached: rank0=0.3947, rank1=0.4246
    { 25930, 25838 }, // serial 1 detached: rank0=0.3957, rank1=0.3943
    { 48477,  3373 }, // serial 2 detached: rank0=0.7397, rank1=0.0515
    { 54052, 50311 }, // serial 3 detached: rank0=0.8248, rank1=0.7677
    { 39878, 30831 }, // serial 4 detached: rank0=0.6085, rank1=0.4704
};
inline constexpr uint16_t kHyperFreeU2Held[4][2] = {
    {  3222, 44482 }, // serial 1 held poly-overlap: rank0=0.0492, rank1=0.6787
    { 24412, 30279 }, // serial 2 held poly-overlap: rank0=0.3725, rank1=0.4620
    { 58178, 25792 }, // serial 3 held poly-overlap: rank0=0.8877, rank1=0.3936
    { 39878, 30831 }, // serial 4 after overlap:    rank0=0.6085, rank1=0.4704
};
inline constexpr uint16_t kHyperFree0[2][3] = {
    { 38666, 60581, 25854 }, // serial 0 (U=3): R=0.5900, C=0.9244, L=0.3945
    { 27335, 20900, 36923 }, // serial 1 (U=3): R=0.4171, C=0.3189, L=0.5634
};
// Detached starts of osc 0 (U=3) of the free hyper profile, rank order right, centre, left; notes 3.2 s apart so that no earlier voice sounds.
inline constexpr int kHyperFree0DetachedNotes = 10;
inline constexpr uint16_t kHyperFree0Detached[kHyperFree0DetachedNotes][3] = {
    { 38666, 60581, 25854 }, { 8582, 51210, 20382 }, { 38946, 46740, 13365 }, { 51503, 39423, 9257 }, { 13716, 17607, 59999 },
    { 25136, 10666, 7871 }, { 34137, 25924, 49818 }, { 37559, 48774, 24824 }, { 26350, 58225, 18305 }, { 43718, 28467, 52904 },
};
inline constexpr uint16_t kHyperFree1[2][7] = {
    { 38673, 40501, 12911,  6337, 14326, 45187, 33744 }, // serial 0: R3=0.5901, L2=0.6180, R1=0.1970, C=0.0967, L1=0.2186, R2=0.6895, L3=0.5149
    {  8520, 11724, 43935, 24019, 56132, 62194, 43313 }, // serial 1 detached: R3=0.1300, L2=0.1789, R1=0.6704, C=0.3665, L1=0.8565, R2=0.9490, L3=0.6609
};
inline constexpr uint16_t kHyperFree1Poly1[7] = {
    27610, 43962, 23953, 56204, 62194, 43307, 48909, // serial 1 poly-overlap: R3=0.4213, L2=0.6708, R1=0.3655, C=0.8576, L1=0.9490, R2=0.6608, L3=0.7463
};
inline constexpr uint16_t kHyperRandomSh0[5][3] = {
    { 25913, 27820, 19490 }, // serial 0: R=0.3954, C=0.4245, L=0.2974
    { 16987, 23482, 29216 }, // serial 1 detached: R=0.2592, C=0.3583, L=0.4458
    { 58307, 55443, 33961 }, // serial 2 detached: R=0.8897, C=0.8460, L=0.5182
    { 28554, 57855, 35750 }, // serial 3 detached: R=0.4357, C=0.8828, L=0.5455
    {  2104, 53615, 33771 }, // serial 4 detached: R=0.0321, C=0.8181, L=0.5153
};
inline constexpr uint16_t kHyperRandomSh0Poly[4][3] = {
    { 16568,  6580, 29295 }, // serial 1 poly-overlap: R=0.2528, C=0.1004, L=0.4470
    { 62810, 22839,  6252 }, // serial 2 poly-overlap: R=0.9584, C=0.3485, L=0.0954
    {   177, 13992, 13337 }, // serial 3 poly-overlap: R=0.0027, C=0.2135, L=0.2035
    {  9601,  1553, 53012 }, // serial 4 poly-overlap: R=0.1465, C=0.0237, L=0.8089
};

// Measured start draws of the standard profile (no FXHyperD) for one and two unison voices, Q0.16 turns, by note serial 0..4. One isolated sine oscillator per
// capture at zero detune with the stereo spread at 100 %, so each lane sits in its own channel: the right lane carries `common` (the same draw for one voice, for
// the right voice of two, and for every oscillator), the left lane the draw `lane[oscillator]` of the oscillator. The second oscillator and the third one
// get their own left draws; the first note starts every context from the same cursor.
struct StandardDraws
{
    uint16_t common[5];
    uint16_t lane[3][5];
};
// Cold common draw from the phase difference of fixed and random sine captures.
inline constexpr uint32_t kColdStandardPhase = 0x0d0bf440u; // Q0.32 turns
// Isolated Osc A, one unison lane. Each row begins at the first possible
// serial for that held-key count. Only the measured part of each row is used.
struct SinglePhaseRow
{
    const uint32_t* draws;
    unsigned count;
    template<unsigned N>
    constexpr SinglePhaseRow (const uint32_t (&values)[N]) noexcept : draws (values), count (N) {}
};

inline constexpr uint32_t kSingleDetached[] = {
    kColdStandardPhase, 0x04617460u, 0x0153df84u, 0x0220e3e4u, 0xc84d7800u, 0xb6dd3700u,
    0xc911f100u, 0xcb966000u, 0xe4352500u, 0x66a22200u, 0xc19b9500u, 0x7cd50c00u, 0xe8a64a00u, 0xe8046800u
};
inline constexpr uint32_t kSingleHeld1[] = {
    0xdb893500u, 0xd0560700u, 0xd7dd3800u, 0x7bb85700u, 0x549ddd00u, 0x31b521c0u,
    0xa6861700u, 0x414ca500u, 0x712f2980u, 0x47a4de00u, 0xb88ba400u, 0x53b91280u, 0x95187100u
};
inline constexpr uint32_t kSingleHeld2[] = {
    0xc4711400u, 0x2fabab80u, 0xff341300u, 0xe8ab5000u, 0x51a74400u, 0x97133800u,
    0xf91e9d00u, 0x9c8cdc00u, 0x8850aa00u, 0xb7d32700u, 0xc115d700u, 0x8eea5500u, 0xebcb3100u
};
inline constexpr uint32_t kSingleHeld3[] = {
    0x6a615800u, 0x81ee0e00u, 0xf425e600u, 0x509a3780u, 0x23b74040u, 0x993c0500u,
    0x6f4cc280u, 0xd4314600u, 0x5d333780u, 0x167395e0u, 0xafecff00u, 0x86f6bc00u
};
inline constexpr uint32_t kSingleHeld4[] = { 0x6d312c80u };
inline constexpr SinglePhaseRow kSingleStandardPhase[] = {
    kSingleDetached, kSingleHeld1, kSingleHeld2, kSingleHeld3, kSingleHeld4
};

inline bool singleStandardPhase (int held, uint32_t serial, uint32_t& phase) noexcept
{
    if (held < 0 || static_cast<unsigned> (held) >= sizeof (kSingleStandardPhase) / sizeof (SinglePhaseRow)
        || serial < static_cast<uint32_t> (held))
        return false;
    const auto& row = kSingleStandardPhase[held];
    const uint32_t index = serial - static_cast<unsigned> (held);
    if (index >= row.count)
        return false;
    phase = row.draws[index];
    return true;
}

inline constexpr StandardDraws kStandardClean = {
    { static_cast<uint16_t> ((kColdStandardPhase + 32768u) >> 16), 1131, 332, 545, 51244 },
    { { 34923, 9107, 23860, 37861, 6369 }, { 14699, 9431, 18559, 39169, 64124 }, { 19726, 57051, 15248, 37332, 30743 } },
};

// The start draws of the noise generator context (a preset with a generated noise source, polyphonic), by the number of keys held when the note starts and by note
// serial 0..11: one isolated sine oscillator per capture, zero detune, stereo spread 100, the phase of each lane against the RandomPhase 0 capture
// (repeated measurements across phrases agree within 0.016 turn). `common` is the right lane (the draw of one voice and of the
// right voice of two), `lane[oscillator]` the left lane of two voices. A note that starts with no key held (a detached note, also while the release of the
// previous one still sounds) reads row 0, which is the serial sequence of the detached notes; a note that starts with keys held reads the row of their number.
inline constexpr int kHeldDrawSerials = 12, kHeldDrawRows = 4;
struct HeldDraws
{
    uint16_t common[kHeldDrawRows][kHeldDrawSerials];
    uint16_t lane[3][kHeldDrawRows][kHeldDrawSerials];
};
inline constexpr HeldDraws kNoiseGenHeld = {
    {
        {  3365, 64318,  1329, 55122, 55183, 15473, 21334, 26897, 51465, 28438, 58318, 47410 },
        {     0,   950, 64888, 12128, 20296, 35334, 20380, 60831,  1759, 60390,  4764, 14049 },
        {     0,     0, 47301, 27329, 18389, 52639, 60431,    52, 64518,  9170, 31573, 59076 },
        {     0,     0,     0,  4684,  5403, 29307, 28323, 10111, 45945, 14682,  5333, 30874 },
    },
    {
        {
            { 35253, 56373, 28825, 29460, 50342, 50250,  7215, 11882, 50374, 51134,  7129,  2898 },
            {     0,  6281, 50722, 17422,  2396, 30534, 39277, 31905, 26108, 31761, 21342, 20975 },
            {     0,     0, 34153, 57554, 25651, 28708, 29716, 47077, 41031,  7385, 28941, 28934 },
            {     0,     0,     0,  2401, 14457, 28775, 59323, 16417, 35047, 22702, 51792, 33941 },
        },
        {
            { 14972, 18637, 29784, 32274, 59823, 50266, 26563, 16923,  6909, 14280, 30768, 50800 },
            {     0, 43680, 48624,  7700, 65456, 37225,  2322, 54624, 38609, 51647, 29060, 33471 },
            {     0,     0, 58961, 58433, 52930, 14575, 44496, 29024, 17088, 56132, 41622, 24831 },
            {     0,     0,     0,  8083,  1702, 60183, 15993,  9785, 62057, 39592, 22234, 43813 },
        },
        {
            { 19858, 46294, 18958, 25135,  3019,  6891,  3673, 39580, 49787,  4141, 34176, 30670 },
            {     0, 39648, 30506, 25356, 14377, 19880, 40820, 21055,  8071, 61551, 49128, 59132 },
            {     0,     0, 19207, 22612,   349,  8921, 30392, 24425, 26521, 16504, 40828, 17780 },
            {     0,     0,     0,  4120, 41023, 42696, 49989, 29664, 23367,  8424, 26217, 35098 },
        },
    },
};

/** The number of held keys a noise generator profile stands for (0 .. 3), -1 for the other profiles. */
inline int noiseGenHeldCount (PrngProfile profile) noexcept
{
    return profile == PrngProfile::noiseGen ? 0 : profile == PrngProfile::noiseGenHeld1 ? 1 : profile == PrngProfile::noiseGenHeld2 ? 2 : profile == PrngProfile::noiseGenHeld3 ? 3 : -1;
}

/** The measured draws of one or two unison voices of a standard-family profile: out[0] is rank 0 (the right lane), out[1] rank 1 (the left lane). False without a measurement. */
inline bool standardDraws (PrngProfile profile, int osc, uint32_t serial, int unison, uint16_t (&out)[2]) noexcept
{
    if (unison < 1 || unison > 2 || osc < 0 || osc > 2)
        return false;
    const int held = noiseGenHeldCount (profile);
    if (held >= 0)
    {
        if (serial >= static_cast<uint32_t> (kHeldDrawSerials) || serial < static_cast<uint32_t> (held))
            return false;
        out[0] = kNoiseGenHeld.common[held][serial];
        out[1] = kNoiseGenHeld.lane[osc][held][serial];
        return true;
    }
    if (profile != PrngProfile::standard || serial >= 5)
        return false;
    out[0] = kStandardClean.common[serial];
    out[1] = kStandardClean.lane[osc][serial];
    return true;
}

// Measured start draws of a monophonic note of the standard profile, Q0.16 turns, by the number of LFOs routed in the modulation matrix (each routed LFO moves the shared
// cursor before the first note, whatever its type, amount or destination; two routes of one LFO count once). A monophonic voice draws the same values at every note, so
// there is no serial: the right lane carries `common` (the draw of one voice, of the right voice of two, of every oscillator), the left lane `lane[oscillator]`. The
// captures are the same isolated sine oscillators as the table above; the rows of two LFOs are the first oscillator opening of the earlier captures.
struct MonoDraws
{
    uint16_t common;
    uint16_t lane[3];
};
inline constexpr MonoDraws kMonoDraws[kMonoLfoProfiles] = {
    { 3339, { 34915, 14715, 19745 } },
    { 45680, { 51800, 31883, 62235 } },
    { 7462, { 57555, 7755, 60950 } },
    { 4153, { 16340, 43015, 19150 } },
    { 23340, { 6728, 38640, 752 } },
    { 34798, { 26300, 14855, 40262 } },
    { 13005, { 39100, 3926, 55640 } },
    { 41720, { 3298, 32555, 49370 } },
    { 19225, { 27825, 13109, 52890 } },
};

/** The measured draws of one or two unison voices of a monophonic note: out[0] is rank 0 (the right lane), out[1] rank 1 (the left lane). False for another profile. */
inline bool monoDraws (PrngProfile profile, int osc, int unison, uint16_t (&out)[2]) noexcept
{
    const int index = static_cast<int> (profile) - static_cast<int> (PrngProfile::monoLfo0);
    if (index < 0 || index >= kMonoLfoProfiles || unison < 1 || unison > 2 || osc < 0 || osc > 2)
        return false;
    out[0] = kMonoDraws[index].common;
    out[1] = kMonoDraws[index].lane[osc];
    return true;
}

inline bool isStandardFamily (PrngProfile profile) noexcept
{
    return profile == PrngProfile::standard || noiseGenHeldCount (profile) >= 0
           || static_cast<int> (profile) >= static_cast<int> (PrngProfile::monoLfo0);
}



// Measured start draws by the history of the starts (Q0.16 turns, rank order of the lanes as in the tables above), for the starts whose row the serial tables above do not
// hold: `family` 1 = free hyper profile, 2 = random S&H hyper profile, 11 = monophonic with three routed LFOs; the key is the note serial and the start history code.
// One isolated oscillator per capture (raw source preset, every other oscillator off, linear detune with every lane at its own frequency), the takes of the cohort
// (no lead-in, one lead-in note, two lead-in notes), the mean of two captures at different pitch and detune. The two rows of the lead at serial 2 (one earlier start over
// a tail, or over a held key) agree within the extraction error, the keys rows differ by the kind of the start.
struct HistoryRow
{
    uint8_t family, lanes, lfos, osc, unison, serial;   // lanes, lfos: the context (see kVoiceDraws), lfos 255 = any
    uint32_t history;
    uint16_t draw[7];
};
inline constexpr HistoryRow kHistoryRows[] = {
    { 1, 8, 255, 0, 3, 2, 28u, { 23486, 13634, 24898 } },
    { 1, 8, 255, 0, 3, 2, 33u, { 23407, 13364, 25040 } },
    { 1, 8, 255, 0, 3, 3, 100u, { 56578, 9592, 37106 } },
    { 1, 8, 255, 1, 7, 2, 28u, { 23484, 56567, 32963, 27590, 60276, 58983, 7963 } },
    { 1, 8, 255, 1, 7, 2, 33u, { 23423, 56750, 32650, 28027, 59886, 59360, 8427 } },
    { 1, 8, 255, 1, 7, 3, 100u, { 56453, 54317, 41167, 4866, 48316, 2004, 59511 } },
    { 1, 1, 255, 1, 1, 3, 86u, { 36831 } },
    { 1, 1, 255, 1, 1, 4, 260u, { 8546 } },
    { 1, 1, 255, 1, 1, 5, 781u, { 52695 } },
    { 1, 1, 255, 1, 1, 4, 302u, { 550 } },
    { 1, 1, 255, 1, 1, 5, 908u, { 21970 } },
    { 1, 1, 255, 1, 1, 6, 2725u, { 55625 } },
    { 1, 1, 255, 0, 2, 3, 86u, { 37040, 44641 } },
    { 1, 1, 255, 0, 2, 4, 260u, { 8482, 20456 } },
    { 1, 1, 255, 0, 2, 5, 781u, { 52564, 15896 } },
    { 1, 1, 255, 0, 2, 4, 302u, { 850, 47530 } },
    { 1, 1, 255, 0, 2, 5, 908u, { 21836, 1289 } },
    { 1, 1, 255, 0, 2, 6, 2725u, { 55528, 27524 } },
    { 2, 2, 255, 0, 3, 1, 9u, { 16294, 7165, 29275 } },
    { 2, 2, 255, 0, 3, 2, 28u, { 41262, 10177, 23423 } },
    { 2, 2, 255, 0, 3, 3, 86u, { 63338, 64232, 61767 } },
    { 2, 2, 255, 0, 3, 4, 260u, { 60136, 7275, 28828 } },
    { 2, 2, 255, 0, 3, 5, 781u, { 458, 10044, 36972 } },
    { 2, 2, 255, 0, 3, 2, 33u, { 40427, 11794, 23364 } },
    { 2, 2, 255, 0, 3, 3, 100u, { 42641, 6584, 28574 } },
    { 2, 2, 255, 0, 3, 4, 302u, { 38211, 56142, 2138 } },
    { 2, 2, 255, 0, 3, 5, 908u, { 55266, 25406, 19869 } },
    { 2, 2, 255, 0, 3, 6, 2725u, { 49766, 60175, 54228 } },
    { 11, 255, 255, 0, 2, 1, 9u, { 6328, 13152 } },
    { 11, 255, 255, 0, 2, 2, 9u, { 1100, 58727 } },
};

inline int historyFamily (PrngProfile profile) noexcept
{
    switch (profile)
    {
        case PrngProfile::hyperFree: case PrngProfile::hyperFreePolyOverlap: case PrngProfile::hyperFreePolyHeld: return 1;
        case PrngProfile::hyperRandomSh: case PrngProfile::hyperRandomShPolyOverlap: return 2;
        default: return static_cast<int> (profile) == static_cast<int> (PrngProfile::monoLfo0) + 3 ? 11 : 0;
    }
}

/** The voice-level draw (rank 0, the same value for every oscillator, a unison of any size) of a start, by the family of the profile, the number of lane draws one start takes
    from the shared stream (the unison voices beyond the first of every enabled drawing oscillator: it sets the stride between the starts), the note serial and the start history.
    Measured on the h-lead base (isolated sine oscillator, hard-panned lanes, the three takes of the cohort, monophonic, every unison 1), the rows that sound: a start over a held key
    (a chord's later notes, legato) continues the phase and draws nothing audible. Q0.16 turns. */
struct VoiceDrawRow
{
    uint8_t family, lanes, lfos, serial;
    uint32_t history;
    uint16_t draw;
};
inline constexpr VoiceDrawRow kVoiceDraws[] = {
    { 1, 0, 0, 1, 9u, 51140 },
    { 1, 0, 0, 2, 9u, 27546 },
    { 1, 0, 0, 3, 27u, 52728 },
    { 1, 0, 0, 4, 27u, 27848 },
    { 1, 0, 0, 5, 81u, 56290 },
    { 1, 0, 0, 6, 81u, 51827 },
};

/** The voice-level draw of a start in Q0.16 turns, or -1 when no row of this family, lane count, serial and history was measured. */
inline int voiceDraw (PrngProfile profile, int lanes, int lfos, uint32_t serial, uint32_t history) noexcept
{
    const int family = historyFamily (profile);
    if (family == 0 || lanes < 0 || history == 0)
        return -1;
    for (const auto& row : kVoiceDraws)
        if (row.family == family && row.lanes == lanes && (row.lfos == 255 || row.lfos == lfos) && row.serial == serial && row.history == history)
            return row.draw;
    return -1;
}

/** The measured draws of a start by its history, or nullptr. */
inline const uint16_t* historyDraws (PrngProfile profile, int lanes, int lfos, int osc, int unison, uint32_t serial, uint32_t history) noexcept
{
    const int family = historyFamily (profile);
    if (family == 0 || history == 0)
        return nullptr;
    for (const auto& row : kHistoryRows)
        if (row.family == family && (row.lanes == 255 || row.lanes == lanes) && (row.lfos == 255 || row.lfos == lfos) && row.osc == osc && row.unison == unison && row.serial == serial && row.history == history)
            return row.draw;
    return nullptr;
}

inline const uint16_t* hyperOpeningDraws (PrngProfile profile, int osc, uint32_t serial, int unison) noexcept
{
    if (profile == PrngProfile::hyperFree || profile == PrngProfile::hyperFreePolyOverlap || profile == PrngProfile::hyperFreePolyHeld)
    {
        const bool held = (profile == PrngProfile::hyperFreePolyHeld) && serial >= 1 && serial < 5;
        if ((unison == 1 && (osc == 0 || osc == 1) && serial < 5) || (unison == 2 && osc == 0 && serial < 5))
            return held ? kHyperFreeU2Held[serial - 1] : kHyperFreeU2[serial];
        if (profile == PrngProfile::hyperFree && osc == 0 && unison == 3 && serial < static_cast<uint32_t> (kHyperFree0DetachedNotes))
            return kHyperFree0Detached[serial];
        if (serial < 2)
        {
            if (osc == 0 && unison == 3)
                return kHyperFree0[serial];
            if (osc == 1 && unison == 7)
                return ((profile == PrngProfile::hyperFreePolyOverlap || held) && serial == 1) ? kHyperFree1Poly1 : kHyperFree1[serial];
        }
    }
    if ((profile == PrngProfile::hyperRandomSh || profile == PrngProfile::hyperRandomShPolyOverlap) && osc == 0 && serial < 5 && unison <= 3)
        return (profile == PrngProfile::hyperRandomShPolyOverlap && serial >= 1) ? kHyperRandomSh0Poly[serial - 1] : kHyperRandomSh0[serial];
    return nullptr;
}
} // namespace synthyboy::synth::classicwt
