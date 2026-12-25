'use strict';

// One cursor per WebSocket binding. A fresh baseline is allowed only
// after welcome or a matching command acknowledgement, never by a
// delayed room.state frame alone.
class ViewCursor {
  constructor() {
    this.active = null;
    this.draft = null;
    this.awaiting = false;
    this.gap = false;
  }

  expectSnapshot(roomId) {
    this.expectedRoom = roomId;
    this.awaiting = true;
    this.draft = null;
    this.gap = false;
  }

  accept(frame) {
    const gp = frame.gp || {};
    const {roomId, stream, seq} = gp;
    if (this.gap) return 'ignore';
    if (!roomId || !stream || !Number.isSafeInteger(seq) || seq < 1)
      return this.missing();

    if (this.awaiting) {
      if (this.expectedRoom && roomId !== this.expectedRoom) return 'ignore';
      if (this.active && this.active.stream === stream) return 'ignore';
      if (frame.t !== 'room.state' || seq !== 1) return this.missing();
      this.draft = {roomId, stream, seq: 0};
      this.awaiting = false;
    }

    const view = this.draft || this.active;
    if (!view || view.roomId !== roomId || view.stream !== stream) return 'ignore';
    if (seq <= view.seq) return 'ignore';
    if (seq !== view.seq + 1) return this.missing();

    // Unknown optional events still consume a sequence number.
    view.seq = seq;
    if (frame.t === 'room.state') view.room = frame;
    if (frame.t === 'm.public') {
      view.public = frame;
      if (view.private && view.private.round !== frame.round) delete view.private;
    }
    if (frame.t === 'm.private' && view.public && view.public.round === frame.round)
      view.private = frame;

    if (!this.draft) return 'update';
    if (!gp.snapshotEnd) return 'collect';
    this.active = this.draft;
    this.draft = null;
    return 'snapshot';
  }

  missing() {
    this.gap = true;
    this.draft = null;
    return 'resync';
  }
}

if (typeof module !== 'undefined') module.exports = ViewCursor;
