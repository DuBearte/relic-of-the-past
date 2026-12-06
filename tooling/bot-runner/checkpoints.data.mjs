/* @layer tooling-scripts @kind data */
const BASE = { sword: 1, shield: 1, hearts: 3, bombs: 10 };
const LW1 = { ...BASE, lamp: 1, boots: 1, hearts: 4 };
const LW2 = { ...LW1, bow: 2, arrows: 30, book: 1, gloves: 1, hearts: 6, pendants: 0x04, rupees: 500 };
const LW3 = { ...LW2, mirror: 2, hookshot: 1, flute: 3, hearts: 7, pendants: 0x07, magic: 1 };
const DW1 = { ...LW3, sword: 2, cape: 1, moonpearl: 1, hammer: 1, hearts: 8, progress: 3 };
const DW2 = { ...DW1, flippers: 1, gloves: 2, firerod: 1, hearts: 10, crystals: 0x02 };
const DW3 = { ...DW2, icerod: 1, bombos: 1, ether: 1, somaria: 1, hearts: 12, crystals: 0x7a };
const LATE = { ...DW3, quake: 1, byrna: 1, sword: 3, shield: 2, armor: 1, hearts: 16, crystals: 0x7f };

// Overworld flags of entrances opened before a checkpoint: [area, mask] (#32).
const POD_OPEN = [0x5e, 0x20];
const TT_OPEN = [0x58, 0x20];

const CHECKPOINTS = [
  { name: 'sanctuary', kind: 'entrance', room: 0x12, items: BASE, progress: 2 },
  { name: 'lost-woods-to-pedestal', kind: 'house', room: 0xe1, items: { ...LW3, pendants: 0x07 }, progress: 2 },
  { name: 'dark-world-village', kind: 'house', room: 0xdb, darkworld: true, items: { ...DW1 }, progress: 3 },
  { name: 'hyrule-castle', kind: 'entrance', room: 0x61, palace: 0, items: { ...BASE, sword: 0, shield: 0 }, progress: 1 },
  { name: 'eastern-palace', kind: 'entrance', room: 0xc9, palace: 4, items: LW1, progress: 2 },
  // Room measures for the Big Key (#139): just inside the cannonball room, and in the Big Key room.
  { name: 'eastern-palace-cannonballs', kind: 'boss', room: 0xc9, boss: 0xb9, palace: 4, items: LW1, progress: 2 },
  { name: 'eastern-palace-big-key-room', kind: 'boss', room: 0xc9, boss: 0xb8, palace: 4, items: LW1, progress: 2 },
  { name: 'eastern-palace-boss', kind: 'boss', room: 0xc9, boss: 0xc8, palace: 4, bigkey: true, items: { ...LW1, bow: 2, arrows: 30 }, progress: 2 },
  // After the Eastern Palace (#139): outside the palace door with the pendant and the bow, no boots yet.
  { name: 'after-eastern-palace', kind: 'house', room: 0xc9, items: { ...BASE, lamp: 1, bow: 2, arrows: 30, hearts: 5, pendants: 0x04 }, progress: 2,
    rooms: { 0xb9: 0x10, 0xb8: 0x10, 0xa8: 0x10, 0xaa: 0x10, 0xa9: 0x10, 0xc8: 0x880 } },
  { name: 'desert-palace', kind: 'entrance', room: 0x84, palace: 6, items: { ...LW2, pendants: 0x04 }, progress: 2 },
  { name: 'desert-palace-boss', kind: 'boss', room: 0x84, boss: 0x33, palace: 6, bigkey: true, items: LW2, progress: 2 },
  { name: 'tower-of-hera', kind: 'entrance', room: 0x77, palace: 20, items: { ...LW2, mirror: 2, pendants: 0x06 }, progress: 2 },
  { name: 'tower-of-hera-boss', kind: 'boss', room: 0x77, boss: 0x07, palace: 20, bigkey: true, items: { ...LW2, mirror: 2, hammer: 1 }, progress: 2 },
  { name: 'castle-tower', kind: 'entrance', room: 0xe0, palace: 8, items: { ...LW3, sword: 2, cape: 1 }, progress: 2 },
  { name: 'castle-tower-boss', kind: 'boss', room: 0xe0, boss: 0x20, palace: 8, items: { ...LW3, sword: 2, cape: 1 }, progress: 2 },
  { name: 'palace-of-darkness', kind: 'entrance', room: 0x4a, palace: 12, darkworld: true, opened: [POD_OPEN], items: DW1, progress: 3 },
  { name: 'palace-of-darkness-boss', kind: 'boss', room: 0x4a, boss: 0x5a, palace: 12, darkworld: true, opened: [POD_OPEN], bigkey: true, items: DW1, progress: 3 },
  { name: 'swamp-palace', kind: 'entrance', room: 0x28, palace: 10, darkworld: true, opened: [POD_OPEN], items: { ...DW1, flippers: 1 }, progress: 3 },
  { name: 'swamp-palace-boss', kind: 'boss', room: 0x28, boss: 0x06, palace: 10, darkworld: true, opened: [POD_OPEN], bigkey: true, items: { ...DW1, flippers: 1 }, progress: 3 },
  { name: 'skull-woods', kind: 'entrance', room: 0x58, palace: 16, darkworld: true, opened: [POD_OPEN], items: DW2, progress: 3 },
  { name: 'skull-woods-boss', kind: 'boss', room: 0x58, boss: 0x29, palace: 16, darkworld: true, opened: [POD_OPEN], bigkey: true, items: DW2, progress: 3 },
  { name: 'thieves-town', kind: 'entrance', room: 0xdb, palace: 22, darkworld: true, opened: [POD_OPEN, TT_OPEN], items: DW2, progress: 3 },
  { name: 'thieves-town-boss', kind: 'boss', room: 0xdb, boss: 0xac, palace: 22, darkworld: true, opened: [POD_OPEN, TT_OPEN], bigkey: true, items: DW2, progress: 3 },
  { name: 'ice-palace', kind: 'entrance', room: 0x0e, palace: 18, darkworld: true, opened: [POD_OPEN], items: DW3, progress: 3 },
  { name: 'ice-palace-boss', kind: 'boss', room: 0x0e, boss: 0xde, palace: 18, darkworld: true, opened: [POD_OPEN], bigkey: true, items: DW3, progress: 3 },
  { name: 'misery-mire', kind: 'entrance', room: 0x98, palace: 14, darkworld: true, opened: [POD_OPEN], items: DW3, progress: 3 },
  { name: 'misery-mire-boss', kind: 'boss', room: 0x98, boss: 0x90, palace: 14, darkworld: true, opened: [POD_OPEN], bigkey: true, items: DW3, progress: 3 },
  { name: 'turtle-rock', kind: 'entrance', room: 0xd6, palace: 24, darkworld: true, opened: [POD_OPEN], items: LATE, progress: 3 },
  { name: 'turtle-rock-boss', kind: 'boss', room: 0xd6, boss: 0xa4, palace: 24, darkworld: true, opened: [POD_OPEN], bigkey: true, items: LATE, progress: 3 },
  { name: 'ganons-tower', kind: 'entrance', room: 0x0c, palace: 26, darkworld: true, opened: [POD_OPEN], items: LATE, progress: 3 },
  { name: 'ganons-tower-boss', kind: 'boss', room: 0x0c, boss: 0x0d, palace: 26, darkworld: true, opened: [POD_OPEN], bigkey: true, items: LATE, progress: 3 },
];

export { CHECKPOINTS };
