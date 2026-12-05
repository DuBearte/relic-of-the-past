/* @layer shared-game @kind logic */
import { evaluateRequirement, get } from '@rotp/game-data';
import type { Requirement } from '@rotp/game-data';
import type { Have } from './route-query.type';

const fewest = (options: string[][]): string[] => options.reduce((best, cur) => (cur.length < best.length ? cur : best), ['impossible']);

const leafMissing = (req: Requirement): string[] => {
  if ('itemId' in req) return [`item:${get('item', req.itemId)?.name ?? req.itemId}`];
  if ('checkId' in req) return [`check:${get('check', req.checkId)?.name ?? req.checkId}`];
  if ('count' in req) return [`count:${req.count.n} of ${req.count.groupId}`];
  return ['impossible'];
};

const missingItems = (req: Requirement, have: Have): string[] => {
  if (evaluateRequirement(req, have.items, have.checks)) return [];
  if ('allOf' in req) return [...new Set(req.allOf.flatMap((sub) => missingItems(sub, have)))];
  if ('anyOf' in req) return fewest(req.anyOf.map((sub) => missingItems(sub, have)));
  return leafMissing(req);
};

export { missingItems };
