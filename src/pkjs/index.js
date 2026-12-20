// WatchRAID - phone side (PebbleKit JS)
// Talks to the Unraid GraphQL API and relays results to the watch.

var Clay = require('@rebble/clay');
var clayConfig = require('./config');
// We handle Clay events ourselves so the API key is never sent to the watch.
var clay = new Clay(clayConfig, null, { autoHandleEvents: false });

var REQ = { OVERVIEW: 0, DOCKER: 1, VMS: 2, DISKS: 3 };
var ACT = { STOP: 0, START: 1 };
var ST = { OFF: 0, OK: 1, WARN: 2, ERR: 3 };
var MAX_ITEMS = 32;
var NAME_LEN = 27;
var STATUS_LEN = 23;
var SETTINGS_KEY = 'unraid-settings';
// Disk temperature thresholds (°C). Unraid's own defaults vary per disk type,
// so these are deliberately loose.
var DISK_WARN_C = 50;
var DISK_HOT_C = 60;

// Index -> Unraid ID, so the watch only has to send back a row number.
var idCache = {};
idCache[REQ.DOCKER] = [];
idCache[REQ.VMS] = [];

// ---------- Settings ----------

function unwrap(v) {
  if (v && typeof v === 'object' && v.hasOwnProperty('value')) return v.value;
  return v;
}

function getSettings() {
  var s = null;
  try { s = JSON.parse(localStorage.getItem(SETTINGS_KEY)); } catch (e) { s = null; }
  if (!s) {
    try { s = JSON.parse(localStorage.getItem('clay-settings')) || {}; } catch (e2) { s = {}; }
  }
  return {
    url: String(unwrap(s.SERVER_URL) || '').trim(),
    key: String(unwrap(s.API_KEY) || '').trim()
  };
}

Pebble.addEventListener('showConfiguration', function () {
  Pebble.openURL(clay.generateUrl());
});

Pebble.addEventListener('webviewclosed', function (e) {
  if (!e || !e.response) return;
  var raw = clay.getSettings(e.response, false);
  var saved = {
    SERVER_URL: String(unwrap(raw.SERVER_URL) || '').trim(),
    API_KEY: String(unwrap(raw.API_KEY) || '').trim()
  };
  localStorage.setItem(SETTINGS_KEY, JSON.stringify(saved));
  console.log('Settings saved for ' + saved.SERVER_URL);
});

// ---------- Message queue (one AppMessage in flight at a time) ----------

var queue = [];
var sending = false;

function send(msg) {
  queue.push({ msg: msg, tries: 0 });
  pump();
}

// Drop queued messages for a request type, so a refresh doesn't stack on top of old data.
// An action RESULT is never dropped: the watch is waiting on it.
function dropQueued(type) {
  var start = sending ? 1 : 0;
  for (var i = queue.length - 1; i >= start; i--) {
    var m = queue[i].msg;
    if (m.REQUEST_TYPE === type && !m.hasOwnProperty('RESULT')) queue.splice(i, 1);
  }
}

function pump() {
  if (sending || queue.length === 0) return;
  sending = true;
  var entry = queue[0];
  Pebble.sendAppMessage(entry.msg, function () {
    queue.shift();
    sending = false;
    pump();
  }, function () {
    entry.tries++;
    if (entry.tries >= 3) {
      console.log('Dropping message after 3 tries');
      queue.shift();
    }
    sending = false;
    setTimeout(pump, 300);
  });
}

function sendError(type, text) {
  dropQueued(type);
  send({ REQUEST_TYPE: type, ERROR: String(text).substring(0, 96) });
}

// A start/stop failed. RESULT marks it as the answer to the action, not to a list load.
function sendActionError(type, text) {
  send({ REQUEST_TYPE: type, RESULT: 0, ERROR: String(text).substring(0, 60) });
}

// ---------- GraphQL ----------

function endpoint(raw) {
  var url = raw.replace(/\/+$/, '');
  if (!/^https?:\/\//i.test(url)) url = 'http://' + url;
  if (!/\/graphql$/.test(url)) url += '/graphql';
  return url;
}

function gql(query, variables, cb) {
  var cfg = getSettings();
  if (!cfg.url || !cfg.key) {
    cb('Add your server URL and API key in the app settings on your phone');
    return;
  }

  var xhr = new XMLHttpRequest();
  xhr.open('POST', endpoint(cfg.url), true);
  xhr.setRequestHeader('Content-Type', 'application/json');
  xhr.setRequestHeader('x-api-key', cfg.key);
  xhr.timeout = 15000;
  xhr.onload = function () {
    if (xhr.status === 401 || xhr.status === 403) { cb('API key was rejected'); return; }
    if (xhr.status === 404) { cb('No Unraid API at this URL'); return; }
    if (xhr.status !== 200) { cb('Server replied HTTP ' + xhr.status); return; }
    var body;
    try { body = JSON.parse(xhr.responseText); } catch (e) { cb('Server sent an unreadable reply'); return; }
    if (body.errors && body.errors.length) {
      console.log('GraphQL errors: ' + JSON.stringify(body.errors));
      if (!body.data) { cb(body.errors[0].message); return; }
    }
    cb(null, body.data, body.errors);
  };
  xhr.onerror = function () { cb("Can't reach the server. Check the URL and that your phone is on the same network"); };
  xhr.ontimeout = function () { cb('Server took too long to reply'); };
  xhr.send(JSON.stringify({ query: query, variables: variables || {} }));
}

// ---------- Formatting helpers ----------

function cut(s, n) {
  s = String(s === undefined || s === null ? '' : s);
  return s.length > n ? s.substring(0, n - 1) + '~' : s;
}

// "SHUT_OFF" / "NEVER_RUN" -> "Shut off" / "Never run"
function sentence(s) {
  s = String(s || '').replace(/_/g, ' ').toLowerCase();
  return s.charAt(0).toUpperCase() + s.substring(1);
}

function size(kb) {
  var bytes = Number(kb) * 1024;
  if (!isFinite(bytes)) return null;
  if (bytes >= 1e12) return { v: (bytes / 1e12).toFixed(1), u: 'TB' };
  return { v: Math.round(bytes / 1e9), u: 'GB' };
}

function uptime(bootIso) {
  var ms = Date.now() - new Date(bootIso).getTime();
  if (!isFinite(ms) || ms < 0) return 'Unknown';
  var mins = Math.floor(ms / 60000);
  var d = Math.floor(mins / 1440);
  var h = Math.floor((mins % 1440) / 60);
  var m = mins % 60;
  return d > 0 ? (d + 'd ' + h + 'h') : (h + 'h ' + m + 'm');
}

function pctInt(v) {
  return (typeof v === 'number' && isFinite(v)) ? Math.round(v) : -1;
}

// ---------- Overview ----------

var OVERVIEW_QUERY =
  'query { ' +
  '  array { state capacity { kilobytes { free used total } } ' +
  '          parityCheckStatus { status progress errors } } ' +
  '  metrics { cpu { percentTotal } memory { percentTotal } } ' +
  '  info { os { uptime } } ' +
  '  notifications { overview { unread { alert warning total } } } ' +
  '}';

function fetchOverview() {
  gql(OVERVIEW_QUERY, null, function (err, data) {
    if (err) { sendError(REQ.OVERVIEW, err); return; }
    var msg = { REQUEST_TYPE: REQ.OVERVIEW };
    var a = data.array;

    if (a) {
      msg.ARRAY_STATE = sentence(a.state);
      msg.STATE = a.state === 'STARTED' ? ST.OK : (a.state === 'STOPPED' ? ST.OFF : ST.WARN);
      var k = a.capacity && a.capacity.kilobytes;
      if (k && Number(k.total) > 0) {
        var used = size(k.used), total = size(k.total);
        msg.USED_PCT = Math.round(Number(k.used) / Number(k.total) * 100);
        msg.CAPACITY = used.u === total.u
          ? used.v + ' of ' + total.v + ' ' + total.u
          : used.v + ' ' + used.u + ' of ' + total.v + ' ' + total.u;
      }
      var pc = a.parityCheckStatus;
      if (pc && pc.status) {
        var ptxt = sentence(pc.status);
        if (pc.status === 'RUNNING' && typeof pc.progress === 'number') ptxt += ' ' + Math.round(pc.progress) + '%';
        if (pc.errors) ptxt += ', ' + pc.errors + ' err';
        msg.PARITY = ptxt;
      }
    }

    var mt = data.metrics;
    if (mt) {
      msg.CPU = pctInt(mt.cpu && mt.cpu.percentTotal);
      msg.RAM = pctInt(mt.memory && mt.memory.percentTotal);
    }
    if (data.info && data.info.os && data.info.os.uptime) {
      msg.UPTIME = uptime(data.info.os.uptime);
    }
    var u = data.notifications && data.notifications.overview && data.notifications.overview.unread;
    if (u) {
      msg.ALERTS = u.alert || 0;
      msg.WARNINGS = u.warning || 0;
    }

    dropQueued(REQ.OVERVIEW);
    send(msg);
  });
}

// ---------- Lists ----------

function sendList(type, items) {
  items = items.slice(0, MAX_ITEMS);
  if (idCache[type]) {
    idCache[type] = items.map(function (it) { return it.id; });
  }
  dropQueued(type);
  send({ REQUEST_TYPE: type, COUNT: items.length });
  items.forEach(function (it, i) {
    send({
      REQUEST_TYPE: type,
      INDEX: i,
      NAME: cut(it.name, NAME_LEN),
      STATUS: cut(it.status, STATUS_LEN),
      STATE: it.state
    });
  });
}

// Running first, then problems, then stopped; alphabetical within each group.
var SORT_RANK = {};
SORT_RANK[ST.OK] = 0;
SORT_RANK[ST.ERR] = 1;
SORT_RANK[ST.WARN] = 2;
SORT_RANK[ST.OFF] = 3;

function byStateThenName(a, b) {
  if (a.state !== b.state) return SORT_RANK[a.state] - SORT_RANK[b.state];
  var an = a.name.toLowerCase(), bn = b.name.toLowerCase();
  return an < bn ? -1 : (an > bn ? 1 : 0);
}

function fetchDocker() {
  gql('query { docker { containers(skipCache: true) { id names state status } } }', null,
    function (err, data) {
      if (err) { sendError(REQ.DOCKER, err); return; }
      var list = (data.docker && data.docker.containers) || [];
      var items = list.map(function (c) {
        var name = (c.names && c.names[0]) ? c.names[0].replace(/^\//, '') : '?';
        var state = c.state === 'RUNNING' ? ST.OK : (c.state === 'PAUSED' ? ST.WARN : ST.OFF);
        return { id: c.id, name: name, status: c.status || sentence(c.state), state: state };
      });
      items.sort(byStateThenName);
      sendList(REQ.DOCKER, items);
    });
}

function fetchVms() {
  gql('query { vms { domains { id name state } } }', null, function (err, data) {
    if (err) { sendError(REQ.VMS, err); return; }
    var list = (data.vms && data.vms.domains) || [];
    var items = list.map(function (v) {
      var state = ST.OFF;
      if (v.state === 'RUNNING') state = ST.OK;
      else if (v.state === 'PAUSED' || v.state === 'PMSUSPENDED' || v.state === 'IDLE') state = ST.WARN;
      else if (v.state === 'CRASHED') state = ST.ERR;
      return {
        id: v.id,
        name: v.name || '?',
        status: v.state === 'SHUTOFF' ? 'Shut off' : sentence(v.state),
        state: state
      };
    });
    items.sort(byStateThenName);
    sendList(REQ.VMS, items);
  });
}

function diskItem(d) {
  var spinning = typeof d.temp === 'number';
  var ok = d.status === 'DISK_OK';
  var status = spinning ? d.temp + '°C' : 'Spun down';
  var state = spinning ? ST.OK : ST.OFF;
  if (spinning && d.temp >= DISK_WARN_C) state = ST.WARN;
  if (spinning && d.temp >= DISK_HOT_C) state = ST.ERR;
  if (!ok) {
    status += ', ' + sentence(String(d.status).replace(/^DISK_/, '')).toLowerCase();
    state = ST.ERR;
  }
  return { name: d.name || '?', status: status, state: state };
}

function fetchDisks() {
  gql('query { array { parities { name status temp } disks { name status temp } caches { name status temp } } }',
    null, function (err, data) {
      if (err) { sendError(REQ.DISKS, err); return; }
      var a = data.array || {};
      var all = [].concat(a.parities || [], a.disks || [], a.caches || []);
      // Empty slots (e.g. an unused second parity) report DISK_NP: not present.
      all = all.filter(function (d) { return d.status !== 'DISK_NP'; });
      sendList(REQ.DISKS, all.map(diskItem));
    });
}

function fetchFor(type) {
  if (type === REQ.OVERVIEW) fetchOverview();
  else if (type === REQ.DOCKER) fetchDocker();
  else if (type === REQ.VMS) fetchVms();
  else if (type === REQ.DISKS) fetchDisks();
}

// ---------- Actions (start/stop) ----------

function doAction(type, action, index) {
  var ids = idCache[type];
  var id = ids && ids[index];
  if (!id) { sendActionError(type, 'List is out of date, hold select to refresh'); return; }
  var verb = action === ACT.START ? 'start' : 'stop';
  var mutation;
  if (type === REQ.DOCKER) {
    mutation = 'mutation($id: PrefixedID!) { docker { ' + verb + '(id: $id) { id state } } }';
  } else if (type === REQ.VMS) {
    mutation = 'mutation($id: PrefixedID!) { vm { ' + verb + '(id: $id) } }';
  } else {
    return;
  }
  var token = ++actionToken;
  gql(mutation, { id: id }, function (err, data, errors) {
    if (err || (errors && errors.length)) {
      sendActionError(type, err || errors[0].message);
      return;
    }
    waitForState(token, type, action, id, Date.now() + ACTION_TIMEOUT_MS[type]);
  });
}

// ---------- Waiting for a start/stop to finish ----------

// A VM shuts down gracefully (ACPI), so it can take a while; containers are quicker.
var ACTION_TIMEOUT_MS = {};
ACTION_TIMEOUT_MS[REQ.DOCKER] = 45000;
ACTION_TIMEOUT_MS[REQ.VMS] = 90000;
var POLL_MS = 2000;
var actionToken = 0;   // a newer action makes an older wait give up quietly

function stateQuery(type) {
  return type === REQ.DOCKER
    ? 'query { docker { containers(skipCache: true) { id state } } }'
    : 'query { vms { domains { id state } } }';
}

function findState(type, data, id) {
  var list = type === REQ.DOCKER
    ? (data.docker && data.docker.containers) || []
    : (data.vms && data.vms.domains) || [];
  for (var i = 0; i < list.length; i++) {
    if (list[i].id === id) return list[i].state;
  }
  return null;
}

function reachedTarget(type, action, state) {
  if (!state) return false;
  if (action === ACT.START) return state === 'RUNNING';
  if (type === REQ.DOCKER) return state !== 'RUNNING' && state !== 'PAUSED';
  return state === 'SHUTOFF' || state === 'CRASHED';
}

function finishAction(type, ok) {
  // RESULT goes first so the watch can play its animation, then the fresh list.
  send({ REQUEST_TYPE: type, RESULT: ok ? 1 : 0 });
  fetchFor(type);
}

function waitForState(token, type, action, id, deadline) {
  if (token !== actionToken) return;
  setTimeout(function () {
    if (token !== actionToken) return;
    gql(stateQuery(type), null, function (err, data) {
      if (token !== actionToken) return;
      // A failed poll is not fatal: keep trying until the deadline.
      if (!err && reachedTarget(type, action, findState(type, data, id))) {
        finishAction(type, true);
      } else if (Date.now() >= deadline) {
        finishAction(type, false);
      } else {
        waitForState(token, type, action, id, deadline);
      }
    });
  }, POLL_MS);
}

// ---------- Watch -> phone ----------

Pebble.addEventListener('ready', function () {
  console.log('WatchRAID PKJS ready');
});

Pebble.addEventListener('appmessage', function (e) {
  var p = e.payload || {};
  if (!p.hasOwnProperty('REQUEST_TYPE')) return;
  var type = p.REQUEST_TYPE;
  if (p.hasOwnProperty('ACTION')) {
    doAction(type, p.ACTION, p.INDEX);
  } else {
    fetchFor(type);
  }
});
