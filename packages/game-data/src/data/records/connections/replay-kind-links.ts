/* @layer shared-game @kind data */
// Links the reference playthrough walked (tooling/bot-runner/ref-playthrough-moves.txt) that the route
// data only had with another kind: pits beside stairs, warp tiles, Skull Woods doors (#160). Pit and warp
// destinations are the rooms' own header bytes and stairs the core's stair scan
// (WasmGetRoomTravelDestinationsFor, WasmGetRoomStairInfoFor). Most tile placements are not known yet.

import type { ConnectionRecord } from '../../types';

const REPLAY_KIND_LINKS: ConnectionRecord[] = [
  // room 0xbe <- 0x9e pit (landing side only)
  {
    id: 'connection-1696',
    screenId: 'screen-432',
    toConnectionId: 'connection-1658',
    kind: 'drop',
    placement: { form: 'area', tiles: [], rect: { x: 0, y: 0, w: 0, h: 0 } },
    canExit: false,
    dungeonId: 'dungeon-010',
    tags: ['tag-076'],
  },
  // room 0x9e -> 0xbe (stairs at row 4, column 47; the pit beside them is connection-1658)
  {
    id: 'connection-1697',
    screenId: 'screen-410',
    toConnectionId: 'connection-1659',
    kind: 'stairs',
    placement: {
      form: 'area',
      rect: { x: 47, y: 3, w: 2, h: 2 },
      tiles: [{ x: 47, y: 3 }, { x: 47, y: 4 }, { x: 48, y: 3 }, { x: 48, y: 4 }],
    },
    canExit: true,
    gameId: { stairIndex: 0 },
    dungeonId: 'dungeon-010',
    tags: ['tag-076'],
  },
  // room 0x5e -> 0x7e (stairs at row 53, column 8; the pit is connection-1686)
  {
    id: 'connection-1698',
    screenId: 'screen-377',
    toConnectionId: 'connection-1699',
    kind: 'stairs',
    placement: {
      form: 'area',
      rect: { x: 8, y: 52, w: 2, h: 2 },
      tiles: [{ x: 8, y: 52 }, { x: 8, y: 53 }, { x: 9, y: 52 }, { x: 9, y: 53 }],
    },
    canExit: true,
    gameId: { stairIndex: 0 },
    dungeonId: 'dungeon-010',
    tags: ['tag-076'],
  },
  // room 0x7e -> 0x5e (stairs at row 52, column 8)
  {
    id: 'connection-1699',
    screenId: 'screen-393',
    toConnectionId: 'connection-1698',
    kind: 'stairs',
    placement: {
      form: 'area',
      rect: { x: 8, y: 51, w: 2, h: 2 },
      tiles: [{ x: 8, y: 51 }, { x: 8, y: 52 }, { x: 9, y: 51 }, { x: 9, y: 52 }],
    },
    canExit: true,
    gameId: { stairIndex: 0 },
    dungeonId: 'dungeon-010',
    tags: ['tag-076'],
  },
  // room 0x0a -> 0x09 (warp tile)
  {
    id: 'connection-1700',
    screenId: 'screen-321',
    toConnectionId: 'connection-1701',
    kind: 'teleport',
    placement: { form: 'area', tiles: [], rect: { x: 0, y: 0, w: 0, h: 0 } },
    canExit: true,
    dungeonId: 'dungeon-006',
    tags: ['tag-076'],
  },
  // room 0x09 <- 0x0a (landing side only)
  {
    id: 'connection-1701',
    screenId: 'screen-320',
    toConnectionId: 'connection-1700',
    kind: 'teleport',
    placement: { form: 'area', tiles: [], rect: { x: 0, y: 0, w: 0, h: 0 } },
    canExit: false,
    dungeonId: 'dungeon-006',
    tags: ['tag-076'],
  },
  // room 0x3a -> 0x0a (pit; the stairs are connection-1006)
  {
    id: 'connection-1702',
    screenId: 'screen-352',
    toConnectionId: 'connection-1703',
    kind: 'hole',
    placement: { form: 'area', tiles: [], rect: { x: 0, y: 0, w: 0, h: 0 } },
    canExit: true,
    dungeonId: 'dungeon-006',
    tags: ['tag-076'],
  },
  // room 0x0a <- 0x3a (landing side only)
  {
    id: 'connection-1703',
    screenId: 'screen-321',
    toConnectionId: 'connection-1702',
    kind: 'drop',
    placement: { form: 'area', tiles: [], rect: { x: 0, y: 0, w: 0, h: 0 } },
    canExit: false,
    dungeonId: 'dungeon-006',
    tags: ['tag-076'],
  },
  // room 0x17 -> 0x27 (pit; the stairs are connection-297)
  {
    id: 'connection-1704',
    screenId: 'screen-104',
    toConnectionId: 'connection-1705',
    kind: 'hole',
    placement: { form: 'area', tiles: [], rect: { x: 0, y: 0, w: 0, h: 0 } },
    canExit: true,
    dungeonId: 'dungeon-005',
    tags: ['tag-076'],
  },
  // room 0x27 <- 0x17 (landing side only)
  {
    id: 'connection-1705',
    screenId: 'screen-109',
    toConnectionId: 'connection-1704',
    kind: 'drop',
    placement: { form: 'area', tiles: [], rect: { x: 0, y: 0, w: 0, h: 0 } },
    canExit: false,
    dungeonId: 'dungeon-005',
    tags: ['tag-076'],
  },
  // room 0x27 -> 0x31 (pit; the stairs are connection-299)
  {
    id: 'connection-1706',
    screenId: 'screen-109',
    toConnectionId: 'connection-1707',
    kind: 'hole',
    placement: { form: 'area', tiles: [], rect: { x: 0, y: 0, w: 0, h: 0 } },
    canExit: true,
    dungeonId: 'dungeon-005',
    tags: ['tag-076'],
  },
  // room 0x31 <- 0x27 (landing side only)
  {
    id: 'connection-1707',
    screenId: 'screen-111',
    toConnectionId: 'connection-1706',
    kind: 'drop',
    placement: { form: 'area', tiles: [], rect: { x: 0, y: 0, w: 0, h: 0 } },
    canExit: false,
    dungeonId: 'dungeon-005',
    tags: ['tag-076'],
  },
  // room 0x31 -> 0x77 (pit; the stairs are connection-300)
  {
    id: 'connection-1708',
    screenId: 'screen-111',
    toConnectionId: 'connection-1709',
    kind: 'hole',
    placement: { form: 'area', tiles: [], rect: { x: 0, y: 0, w: 0, h: 0 } },
    canExit: true,
    dungeonId: 'dungeon-005',
    tags: ['tag-076'],
  },
  // room 0x77 <- 0x31 (landing side only)
  {
    id: 'connection-1709',
    screenId: 'screen-132',
    toConnectionId: 'connection-1708',
    kind: 'drop',
    placement: { form: 'area', tiles: [], rect: { x: 0, y: 0, w: 0, h: 0 } },
    canExit: false,
    dungeonId: 'dungeon-005',
    tags: ['tag-076'],
  },
  // room 0x54 -> 0x34 (pit; the stairs are connection-650)
  {
    id: 'connection-1710',
    screenId: 'screen-368',
    toConnectionId: 'connection-1711',
    kind: 'hole',
    placement: { form: 'area', tiles: [], rect: { x: 0, y: 0, w: 0, h: 0 } },
    canExit: true,
    dungeonId: 'dungeon-007',
    tags: ['tag-076'],
  },
  // room 0x34 <- 0x54 (landing side only)
  {
    id: 'connection-1711',
    screenId: 'screen-346',
    toConnectionId: 'connection-1710',
    kind: 'drop',
    placement: { form: 'area', tiles: [], rect: { x: 0, y: 0, w: 0, h: 0 } },
    canExit: false,
    dungeonId: 'dungeon-007',
    tags: ['tag-076'],
  },
  // room 0x39 -> 0x29 (pit into Mothula's room)
  {
    id: 'connection-1712',
    screenId: 'screen-351',
    toConnectionId: 'connection-1713',
    kind: 'hole',
    placement: { form: 'area', tiles: [], rect: { x: 0, y: 0, w: 0, h: 0 } },
    canExit: true,
    dungeonId: 'dungeon-008',
    tags: ['tag-076'],
  },
  // room 0x29 <- 0x39 (landing side only)
  {
    id: 'connection-1713',
    screenId: 'screen-342',
    toConnectionId: 'connection-1712',
    kind: 'drop',
    placement: { form: 'area', tiles: [], rect: { x: 0, y: 0, w: 0, h: 0 } },
    canExit: false,
    dungeonId: 'dungeon-008',
    tags: ['tag-076'],
  },
  // room 0xe8 -> 0xf8 (Superbunny Cave pit; the stairs are connection-883)
  {
    id: 'connection-1714',
    screenId: 'screen-463',
    toConnectionId: 'connection-1715',
    kind: 'hole',
    placement: { form: 'area', tiles: [], rect: { x: 0, y: 0, w: 0, h: 0 } },
    canExit: true,
    tags: ['tag-076'],
  },
  // room 0xf8 <- 0xe8 (landing side only)
  {
    id: 'connection-1715',
    screenId: 'screen-457',
    toConnectionId: 'connection-1714',
    kind: 'drop',
    placement: { form: 'area', tiles: [], rect: { x: 0, y: 0, w: 0, h: 0 } },
    canExit: false,
    tags: ['tag-076'],
  },
  // area 0x49 -> room 0x58 (Skull Woods hole; Link fell at 0300,0208)
  {
    id: 'connection-1716',
    screenId: 'screen-262',
    toConnectionId: 'connection-1717',
    kind: 'hole',
    placement: { form: 'area', tiles: [], rect: { x: 0, y: 0, w: 0, h: 0 } },
    canExit: true,
    dungeonId: 'dungeon-008',
    tags: ['tag-081'],
  },
  // room 0x58 <- area 0x49 (landing side only)
  {
    id: 'connection-1717',
    screenId: 'screen-371',
    toConnectionId: 'connection-1716',
    kind: 'drop',
    placement: { form: 'area', tiles: [], rect: { x: 0, y: 0, w: 0, h: 0 } },
    canExit: false,
    dungeonId: 'dungeon-008',
    tags: ['tag-075'],
  },
  // area 0x40 -> room 0x56 (Skull Woods door; Link walked in at 00e8,0209)
  {
    id: 'connection-1718',
    screenId: 'screen-244',
    toConnectionId: 'connection-1719',
    kind: 'entrance',
    placement: { form: 'area', tiles: [], rect: { x: 0, y: 0, w: 0, h: 0 } },
    canExit: true,
    dungeonId: 'dungeon-008',
    tags: ['tag-081'],
  },
  // room 0x56 -> area 0x40 (south door)
  {
    id: 'connection-1719',
    screenId: 'screen-369',
    toConnectionId: 'connection-1718',
    kind: 'entrance',
    placement: { form: 'border', side: 'south', rect: { x: 15, y: 63, w: 2, h: 1 }, tiles: [] },
    canExit: true,
    dungeonId: 'dungeon-008',
    tags: ['tag-075'],
  },
  // room 0xea -> 0xfa (Spectacle Rock Cave pit; the stairs are connection-1607)
  {
    id: 'connection-1720',
    screenId: 'screen-179',
    toConnectionId: 'connection-1721',
    kind: 'hole',
    placement: { form: 'area', tiles: [], rect: { x: 0, y: 0, w: 0, h: 0 } },
    canExit: true,
    tags: ['tag-076'],
  },
  // room 0xfa <- 0xea (landing side only)
  {
    id: 'connection-1721',
    screenId: 'screen-180',
    toConnectionId: 'connection-1720',
    kind: 'drop',
    placement: { form: 'area', tiles: [], rect: { x: 0, y: 0, w: 0, h: 0 } },
    canExit: false,
    tags: ['tag-076'],
  },
];

export { REPLAY_KIND_LINKS };
