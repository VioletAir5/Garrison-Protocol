'use strict';
const assert = require('assert').strict;
const ViewCursor = require('../examples/view-cursor');
const cursor = new ViewCursor();

function frame(stream, seq, t = 'room.state', extra = {}) {
  return {t, gp: {roomId: 'r1', stream, seq, ...extra}};
}
const baseline = stream => frame(stream, 1, 'room.state', {snapshotEnd: true});
assert.equal(cursor.accept(baseline('a')), 'ignore');
cursor.expectSnapshot('r1');
assert.equal(cursor.accept(baseline('a')), 'snapshot');
assert.equal(cursor.accept(frame('a', 2)), 'update');
assert.equal(cursor.accept(frame('a', 2)), 'ignore');
assert.equal(cursor.accept(frame('a', 3, 'future.optional')), 'update');
assert.equal(cursor.accept(frame('a', 5)), 'resync');
assert.equal(cursor.accept(frame('a', 6)), 'ignore');
assert.equal(cursor.active.seq, 3);
cursor.expectSnapshot('r1');
assert.equal(cursor.accept(baseline('a')), 'ignore');
assert.equal(cursor.accept(frame('b', 1)), 'collect');
assert.equal(cursor.active.stream, 'a');
assert.equal(cursor.accept(frame('a', 4)), 'ignore');
assert.equal(cursor.accept({...frame('b', 2, 'm.public'), round: 1}), 'collect');
assert.equal(cursor.active.stream, 'a');
assert.equal(cursor.accept({...frame('b', 3, 'm.private', {snapshotEnd:true}), round:1}), 'snapshot');
assert.equal(cursor.active.private.round, 1);
assert.equal(cursor.accept(baseline('a')), 'ignore');
assert.equal(cursor.accept({...frame('b', 4, 'm.public'), round:2}), 'update');
assert.equal(cursor.active.private, undefined);
assert.equal(cursor.accept(frame('b', 5, 'room.state', {roomId:'r2'})), 'ignore');
assert.equal(cursor.active.seq, 4);
cursor.expectSnapshot('r1');
assert.equal(cursor.accept(frame('c', 2)), 'resync');
assert.equal(cursor.active.stream, 'b');
console.log('ViewCursor OK: baseline, duplicate, gap, resync, stale stream, atomic snapshot, round change');
