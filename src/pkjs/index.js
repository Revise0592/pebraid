// Unraid for Pebble - phone side (PebbleKit JS)
// Talks to the Unraid GraphQL API and relays results to the watch.

var Clay = require('@rebble/clay');
var clayConfig = require('./config');
// We handle Clay events ourselves so the API key is never sent to the watch.
var clay = new Clay(clayConfig, null, { autoHandleEvents: false });

var REQ = { OVERVIEW: 0, DOCKER: 1, VMS: 2, DISKS: 3 };
var ACT = { STOP: 0, START: 1 };
var MAX_ITEMS = 32;
var NAME_LEN = 27;
var STATUS_LEN = 23;
var SETTINGS_KEY = 'unraid-settings';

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
    url: (unwrap(s.SERVER_URL) || '').trim(),
    key: (unwrap(s.API_KEY) || '').trim()
  };
}

Pebble.addEventListener('showConfiguration', function () {
  Pebble.openURL(clay.generateUrl());
});

Pebble.addEventListener('webviewclosed', function (e) {
  if (!e || !e.response) return;
  var raw = clay.getSettings(e.response, false);
  var saved = {
    SERVER_URL: unwrap(raw.SERVER_URL) || '',
    API_KEY: unwrap(raw.API_KEY) || ''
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
  send({ REQUEST_TYPE: type, ERROR: String(text).substring(0, 100) });
}

// ---------- GraphQL ----------

function gql(query, variables, cb) {
  var cfg = getSettings();
  if (!cfg.url || !cfg.key) {
    cb('Set URL and API key in the app settings');
    return;
  }
  var url = cfg.url.replace(/\/+$/, '');
  if (!/\/graphql$/.test(url)) url += '/graphql';

  var xhr = new XMLHttpRequest();
  xhr.open('POST', url, true);
  xhr.setRequestHeader('Content-Type', 'application/json');
  xhr.setRequestHeader('x-api-key', cfg.key);
  xhr.timeout = 15000;
  xhr.onload = function () {
    if (xhr.status !== 200) {
      cb('HTTP ' + xhr.status);
      return;
    }
    var body;
    try { body = JSON.parse(xhr.responseText); } catch (e) { cb('Bad response'); return; }
    if (body.errors && body.errors.length) {
      console.log('GraphQL errors: ' + JSON.stringify(body.errors));
      if (!body.data) { cb(body.errors[0].message); return; }
    }
    cb(null, body.data, body.errors);
  };
  xhr.onerror = function () { cb('Cannot reach server'); };
  xhr.ontimeout = function () { cb('Server timed out'); };
  xhr.send(JSON.stringify({ query: query, variables: variables || {} }));
}

// ---------- Formatting helpers ----------

function cut(s, n) {
  s = String(s === undefined || s === null ? '' : s);
  return s.length > n ? s.substring(0, n - 1) + '~' : s;
}

function tb(kb) {
  var bytes = Number(kb) * 1024;
  if (!isFinite(bytes)) return '?';
  return (bytes / 1e12).toFixed(1);
}

function uptime(bootIso) {
  var ms = Date.now() - new Date(bootIso).getTime();
  if (!isFinite(ms) || ms < 0) return '?';
  var mins = Math.floor(ms / 60000);
  var d = Math.floor(mins / 1440);
  var h = Math.floor((mins % 1440) / 60);
  var m = mins % 60;
  return d > 0 ? (d + 'd ' + h + 'h') : (h + 'h ' + m + 'm');
}

function pct(v) {
  return (typeof v === 'number') ? Math.round(v) + '%' : '?';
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
    var lines = [];
    var a = data.array;
    if (a) {
      lines.push('Array: ' + a.state);
      var k = a.capacity && a.capacity.kilobytes;
      if (k) {
        var used = Number(k.used), total = Number(k.total);
        var p = total > 0 ? Math.round(used / total * 100) + '%' : '?';
        lines.push('Used ' + tb(k.used) + '/' + tb(k.total) + ' TB (' + p + ')');
      }
    }
    var mt = data.metrics;
    if (mt) {
      lines.push('CPU ' + pct(mt.cpu && mt.cpu.percentTotal) +
                 '  RAM ' + pct(mt.memory && mt.memory.percentTotal));
    }
    if (data.info && data.info.os && data.info.os.uptime) {
      lines.push('Up ' + uptime(data.info.os.uptime));
    }
    var pc = a && a.parityCheckStatus;
    if (pc) {
      var ptxt = 'Parity: ' + pc.status;
      if (pc.status === 'RUNNING' && typeof pc.progress === 'number') ptxt += ' ' + pc.progress + '%';
      if (pc.errors) ptxt += ' (' + pc.errors + ' err)';
      lines.push(ptxt);
    }
    var u = data.notifications && data.notifications.overview && data.notifications.overview.unread;
    if (u) {
      lines.push('Alerts ' + u.alert + '  Warn ' + u.warning);
    }
    lines.push('');
    lines.push('SELECT to refresh');
    send({ REQUEST_TYPE: REQ.OVERVIEW, OVERVIEW_TEXT: lines.join('\n').substring(0, 500) });
  });
}

// ---------- Lists ----------

function sendList(type, items) {
  items = items.slice(0, MAX_ITEMS);
  if (idCache[type]) {
    idCache[type] = items.map(function (it) { return it.id; });
  }
  send({ REQUEST_TYPE: type, COUNT: items.length });
  items.forEach(function (it, i) {
    send({
      REQUEST_TYPE: type,
      INDEX: i,
      NAME: cut(it.name, NAME_LEN),
      STATUS: cut(it.status, STATUS_LEN),
      RUNNING: it.running ? 1 : 0
    });
  });
}

function byRunningThenName(a, b) {
  if (a.running !== b.running) return a.running ? -1 : 1;
  return a.name.toLowerCase() < b.name.toLowerCase() ? -1 : 1;
}

function fetchDocker() {
  gql('query { docker { containers(skipCache: true) { id names state status } } }', null,
    function (err, data) {
      if (err) { sendError(REQ.DOCKER, err); return; }
      var list = (data.docker && data.docker.containers) || [];
      var items = list.map(function (c) {
        var name = (c.names && c.names[0]) ? c.names[0].replace(/^\//, '') : '?';
        return { id: c.id, name: name, status: c.status || c.state, running: c.state === 'RUNNING' };
      });
      items.sort(byRunningThenName);
      sendList(REQ.DOCKER, items);
    });
}

function fetchVms() {
  gql('query { vms { domains { id name state } } }', null, function (err, data) {
    if (err) { sendError(REQ.VMS, err); return; }
    var list = (data.vms && data.vms.domains) || [];
    var items = list.map(function (v) {
      return {
        id: v.id,
        name: v.name || '?',
        status: String(v.state).toLowerCase(),
        running: v.state === 'RUNNING'
      };
    });
    items.sort(byRunningThenName);
    sendList(REQ.VMS, items);
  });
}

function diskItem(d) {
  var temp = (typeof d.temp === 'number') ? d.temp + '\u00B0C' : 'spun down';
  var ok = d.status === 'DISK_OK';
  return {
    name: d.name || '?',
    status: ok ? temp : temp + ' ' + String(d.status).replace(/^DISK_/, ''),
    running: ok
  };
}

function fetchDisks() {
  gql('query { array { parities { name status temp } disks { name status temp } caches { name status temp } } }',
    null, function (err, data) {
      if (err) { sendError(REQ.DISKS, err); return; }
      var a = data.array || {};
      var all = [].concat(a.parities || [], a.disks || [], a.caches || []);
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
  if (!id) { sendError(type, 'Unknown item, refresh'); return; }
  var verb = action === ACT.START ? 'start' : 'stop';
  var mutation;
  if (type === REQ.DOCKER) {
    mutation = 'mutation($id: PrefixedID!) { docker { ' + verb + '(id: $id) { id state } } }';
  } else if (type === REQ.VMS) {
    mutation = 'mutation($id: PrefixedID!) { vm { ' + verb + '(id: $id) } }';
  } else {
    return;
  }
  gql(mutation, { id: id }, function (err, data, errors) {
    if (err || (errors && errors.length)) {
      sendError(type, err || errors[0].message);
      return;
    }
    // Give Unraid a moment, then refresh the list.
    setTimeout(function () { fetchFor(type); }, 1500);
  });
}

// ---------- Watch -> phone ----------

Pebble.addEventListener('ready', function () {
  console.log('Unraid PKJS ready');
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