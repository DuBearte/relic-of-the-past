/* @layer tests @kind test */
import { describe, expect, it } from 'vitest';
import { findRoute, resolveScreen } from '../../src/route-query';

const LINKS_HOUSE_AREA = 'ow:0x2c';
const EASTERN_PALACE_ENTRANCE = 'room:0xc9';
const VITREOUS = 'room:0x90';
const ZELDAS_CELL = 'room:0x80';
const SANCTUARY = 'room:0x12';
const THRONE_ROOM = 'room:0x51';
const BEHIND_SANCTUARY = 'room:0x02';
const SANCTUARY_GROUNDS = 'ow:0x13';
const DEATH_MOUNTAIN_SW = 'ow:0x0b';

describe('findRoute', { tags: ['standard'] }, () => {
  it('resolves screens by overworld area, room and name', () => {
    const byArea = resolveScreen(LINKS_HOUSE_AREA);
    expect(byArea).toMatch(/^screen-/);
    expect(resolveScreen(byArea)).toBe(byArea);
    expect(resolveScreen(EASTERN_PALACE_ENTRANCE)).not.toBe(byArea);
  });

  it('walks from Link\'s house to the Eastern Palace with nothing', () => {
    const answer = findRoute({ from: LINKS_HOUSE_AREA, to: EASTERN_PALACE_ENTRANCE, items: [] });
    expect(answer.reachable).toBe(true);
    expect(answer.missing).toEqual([]);
    expect(answer.steps.at(-1)?.to).toBe(resolveScreen(EASTERN_PALACE_ENTRANCE));
  });

  it('names what is missing for a dark world boss', () => {
    const answer = findRoute({ from: LINKS_HOUSE_AREA, to: VITREOUS, items: [] });
    expect(answer.connected).toBe(true);
    expect(answer.reachable).toBe(false);
    expect(answer.missing).toContain('moonpearl');
    expect(answer.steps.some((s) => s.missing.length > 0)).toBe(true);
  });

  it('keeps Zelda\'s escort under a roof: cell to Sanctuary through the throne room and the sewers', () => {
    const outdoors = findRoute({ from: ZELDAS_CELL, to: SANCTUARY, items: [] });
    const indoors = findRoute({ from: ZELDAS_CELL, to: SANCTUARY, items: [], indoors: true });
    expect(outdoors.steps.some((s) => s.to === resolveScreen('ow:0x1b'))).toBe(true);
    expect(indoors.reachable).toBe(true);
    const rooms = indoors.steps.map((s) => s.to);
    expect(rooms).toContain(resolveScreen(THRONE_ROOM));
    expect(rooms).toContain(resolveScreen(BEHIND_SANCTUARY));
    expect(rooms).not.toContain(resolveScreen('ow:0x1b'));
  });

  it('does not route through a connection the caller says is shut', () => {
    const open = findRoute({ from: THRONE_ROOM, to: 'room:0x41', items: [] });
    const shut = findRoute({ from: THRONE_ROOM, to: 'room:0x41', items: [], closed: [open.steps[0]?.connectionId ?? ('' as never)] });
    expect(open.steps).toHaveLength(1);
    expect(shut.steps.map((s) => s.connectionId)).not.toContain(open.steps[0]?.connectionId);
  });

  it('asks for keys only when keys are not assumed', () => {
    const withKeys = findRoute({ from: LINKS_HOUSE_AREA, to: VITREOUS, items: [] });
    const without = findRoute({ from: LINKS_HOUSE_AREA, to: VITREOUS, items: [], keys: 'none' });
    expect(withKeys.missing.some((m) => m.startsWith('bigkey:'))).toBe(false);
    expect(without.missing.some((m) => m.startsWith('bigkey:') || m.startsWith('smallkey:'))).toBe(true);
  });

  it('treats an overworld edge with no walkable crossing in the core as closed', () => {
    const answer = findRoute({ from: SANCTUARY_GROUNDS, to: DEATH_MOUNTAIN_SW, items: [] });
    const direct = answer.steps.find((s) => s.from === resolveScreen(SANCTUARY_GROUNDS) && s.to === resolveScreen(DEATH_MOUNTAIN_SW));
    expect(direct?.missing ?? ['no-walkable-crossing']).toContain('no-walkable-crossing');
  });
});
