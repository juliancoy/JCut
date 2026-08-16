"use strict";

const DATA_URL = "runtime_hierarchy_graph.json";
const canvas = document.querySelector("#graph");
const context = canvas.getContext("2d");
const elements = {
  freshness: document.querySelector("#freshness"),
  metrics: document.querySelector("#metric-grid"),
  viewMode: document.querySelector("#view-mode"),
  layoutMode: document.querySelector("#layout-mode"),
  sizeMetric: document.querySelector("#size-metric"),
  colorMode: document.querySelector("#color-mode"),
  focusDepth: document.querySelector("#focus-depth"),
  search: document.querySelector("#search"),
  edgeStrength: document.querySelector("#edge-strength"),
  edgeStrengthLabel: document.querySelector("#edge-strength-label"),
  fit: document.querySelector("#fit-graph"),
  clear: document.querySelector("#clear-selection"),
  centralityList: document.querySelector("#centrality-list"),
  findingTabs: document.querySelector("#finding-tabs"),
  findingList: document.querySelector("#finding-list"),
  caption: document.querySelector("#graph-caption"),
  status: document.querySelector("#graph-status"),
  empty: document.querySelector("#graph-empty"),
  tooltip: document.querySelector("#graph-tooltip"),
  details: document.querySelector("#details"),
};

const state = {
  payload: null,
  model: null,
  positions: new Map(),
  groupLabels: [],
  visibleNodes: [],
  visibleEdges: [],
  selected: null,
  emphasized: new Set(),
  hovered: null,
  finding: "stacks",
  camera: { x: 0, y: 0, scale: 1 },
  dragging: null,
  renderPending: false,
};

function formatNumber(value) {
  return new Intl.NumberFormat().format(value || 0);
}

function stableHash(text) {
  let hash = 2166136261;
  for (let index = 0; index < text.length; index += 1) {
    hash ^= text.charCodeAt(index);
    hash = Math.imul(hash, 16777619);
  }
  return hash >>> 0;
}

function binaryColor(binary) {
  const hue = stableHash(binary || "unknown") % 360;
  return `hsl(${hue} 58% 61%)`;
}

function originColor(origin) {
  return {
    local: "#54d6cf",
    system: "#f4b860",
    special: "#7b8e9b",
  }[origin] || "#7b8e9b";
}

function edgeColor(edge) {
  return edge.cross_binary ? "#f4b860" : "#54d6cf";
}

function formatPercent(value) {
  return `${Number(value || 0).toFixed(2)}%`;
}

function assignPercentiles(nodes, valueKey, percentileKey) {
  const ordered = [...nodes].sort((left, right) =>
    (left.centrality[valueKey] || 0) - (right.centrality[valueKey] || 0)
      || left.id.localeCompare(right.id));
  const denominator = Math.max(1, ordered.length - 1);
  ordered.forEach((node, index) => { node.centrality[percentileKey] = index / denominator; });
}

function annotateCentrality(model) {
  const nodeById = new Map(model.nodes.map((node) => [node.id, node]));
  const outgoing = new Map(model.nodes.map((node) => [node.id, []]));
  const incoming = new Map(model.nodes.map((node) => [node.id, []]));
  model.edges.forEach((edge) => {
    if (!nodeById.has(edge.source) || !nodeById.has(edge.target)) return;
    outgoing.get(edge.source).push(edge);
    incoming.get(edge.target).push(edge);
  });
  const count = Math.max(1, model.nodes.length);
  let ranks = new Map(model.nodes.map((node) => [node.id, 1 / count]));
  const damping = 0.85;
  for (let iteration = 0; iteration < 40; iteration += 1) {
    const next = new Map(model.nodes.map((node) => [node.id, (1 - damping) / count]));
    let dangling = 0;
    model.nodes.forEach((node) => {
      const edges = outgoing.get(node.id);
      const totalWeight = edges.reduce((total, edge) => total + edge.weight, 0);
      if (!totalWeight) {
        dangling += ranks.get(node.id);
        return;
      }
      edges.forEach((edge) => {
        next.set(edge.target, next.get(edge.target)
          + damping * ranks.get(node.id) * edge.weight / totalWeight);
      });
    });
    if (dangling) {
      const share = damping * dangling / count;
      model.nodes.forEach((node) => next.set(node.id, next.get(node.id) + share));
    }
    ranks = next;
  }
  model.nodes.forEach((node) => {
    const inEdges = incoming.get(node.id);
    const outEdges = outgoing.get(node.id);
    node.centrality = {
      pagerank: ranks.get(node.id),
      fan_in: inEdges.length,
      fan_out: outEdges.length,
      degree: new Set([
        ...inEdges.map((edge) => edge.source),
        ...outEdges.map((edge) => edge.target),
      ]).size,
      weighted_degree: [...inEdges, ...outEdges].reduce((total, edge) => total + edge.weight, 0),
    };
  });
  assignPercentiles(model.nodes, "pagerank", "pagerank_percentile");
  assignPercentiles(model.nodes, "degree", "degree_percentile");
  assignPercentiles(model.nodes, "fan_in", "fan_in_percentile");
  assignPercentiles(model.nodes, "fan_out", "fan_out_percentile");
  ["pagerank", "degree", "fan_in", "fan_out"].forEach((metric) => {
    const maximum = Math.max(...model.nodes.map((node) => node.centrality[metric]), 1e-12);
    model.nodes.forEach((node) => {
      node.centrality[`${metric}_normalized`] = node.centrality[metric] / maximum;
    });
  });
  ["inclusive_samples", "self_samples", "root_samples"].forEach((metric) => {
    const maximum = Math.max(...model.nodes.map((node) => node.metrics?.[metric] || 0), 1e-12);
    model.nodes.forEach((node) => {
      node.centrality[`${metric}_normalized`] = (node.metrics?.[metric] || 0) / maximum;
    });
  });
  return model;
}

function centralityValue(node, metric = elements.sizeMetric?.value || "inclusive_samples") {
  if (metric === "uniform") return 0.45;
  return node.centrality?.[`${metric}_normalized`] || 0;
}

function centralityRawValue(node, metric = elements.sizeMetric?.value || "inclusive_samples") {
  if (metric === "uniform") return 1;
  if (metric === "pagerank" || metric === "degree" || metric === "fan_in" || metric === "fan_out") {
    return node.centrality?.[metric] || 0;
  }
  return node.metrics?.[metric] || 0;
}

function centralityMetricLabel(metric = elements.sizeMetric?.value || "inclusive_samples") {
  return {
    inclusive_samples: "inclusive samples",
    self_samples: "self samples",
    pagerank: "PageRank",
    fan_in: "fan-in",
    fan_out: "fan-out",
    degree: "degree",
    uniform: "uniform",
  }[metric] || metric;
}

function nodeRadius(node) {
  return 4 + 15 * Math.sqrt(centralityValue(node));
}

function createFunctionNode(node) {
  return {
    ...node,
    label: node.symbol,
    metrics: {
      inclusive_samples: node.inclusive_samples,
      self_samples: node.self_samples,
      root_samples: node.root_samples,
      mean_depth: node.mean_depth,
      max_depth: node.max_depth,
    },
    searchText: [
      node.symbol, node.binary_display, node.origin,
      node.local ? "local" : "external",
      node.primary_executable ? "primary" : "",
    ].filter(Boolean).join(" ").toLowerCase(),
  };
}

function createBinaryNode(node) {
  return {
    ...node,
    label: node.label || node.id,
    binary_display: node.path,
    metrics: {
      inclusive_samples: node.inclusive_samples,
      self_samples: node.self_samples,
      root_samples: node.root_samples,
      mean_depth: node.mean_depth,
      max_depth: node.max_depth,
    },
    searchText: [node.path, node.origin, node.local ? "local" : "external"].join(" ").toLowerCase(),
  };
}

function normalizeModel(mode) {
  const payload = state.payload;
  if (mode === "function") {
    const nodes = payload.nodes.map(createFunctionNode);
    const edges = payload.edges.map((edge, index) => ({
      ...edge,
      id: `function:${index}`,
      weight: edge.samples,
    }));
    return annotateCentrality({ mode, nodes, edges, title: "Function runtime graph" });
  }
  if (mode === "local") {
    const localIds = new Set(payload.nodes.filter((node) => node.local).map((node) => node.id));
    const nodes = payload.nodes.filter((node) => localIds.has(node.id)).map(createFunctionNode);
    const edges = payload.local_edges
      .filter((edge) => localIds.has(edge.source) && localIds.has(edge.target))
      .map((edge, index) => ({
        ...edge,
        id: `local:${index}`,
        weight: edge.samples,
      }));
    return annotateCentrality({ mode, nodes, edges, title: "Local function runtime graph" });
  }
  const nodes = payload.binary_nodes.map(createBinaryNode);
  const edges = payload.binary_edges.map((edge, index) => ({
    ...edge,
    id: `binary:${index}`,
    source: edge.source_binary,
    target: edge.target_binary,
    weight: edge.samples,
  }));
  return annotateCentrality({ mode, nodes, edges, title: "Binary transition graph" });
}

function layoutModel() {
  const nodes = state.model.nodes;
  const positions = new Map();
  const layout = elements.layoutMode.value;
  const orderedByCentrality = [...nodes].sort((left, right) =>
    right.centrality.pagerank - left.centrality.pagerank || left.id.localeCompare(right.id));
  state.groupLabels = [];

  if (layout === "centrality") {
    if (orderedByCentrality.length) positions.set(orderedByCentrality[0].id, { x: 0, y: 0 });
    let index = 1;
    let ring = 1;
    while (index < orderedByCentrality.length) {
      const radius = ring * 42;
      const capacity = Math.max(6, Math.floor(2 * Math.PI * radius / 34));
      const members = orderedByCentrality.slice(index, index + capacity);
      members.forEach((node, memberIndex) => {
        const angle = 2 * Math.PI * memberIndex / members.length - Math.PI / 2;
        positions.set(node.id, { x: Math.cos(angle) * radius, y: Math.sin(angle) * radius });
      });
      index += members.length;
      ring += 1;
    }
    state.groupLabels.push({ x: 0, y: -24, text: "runtime core" });
  } else if (layout === "hierarchy" && state.model.mode !== "binary") {
    const groups = new Map();
    nodes.forEach((node) => {
      const key = String(Math.round(node.metrics.mean_depth || 0));
      if (!groups.has(key)) groups.set(key, []);
      groups.get(key).push(node);
    });
    const orderedGroups = [...groups.entries()].sort((left, right) => Number(left[0]) - Number(right[0]));
    orderedGroups.forEach(([depth, members], groupIndex) => {
      members.sort((left, right) =>
        right.metrics.inclusive_samples - left.metrics.inclusive_samples
          || left.binary_display.localeCompare(right.binary_display)
          || left.id.localeCompare(right.id));
      state.groupLabels.push({ x: groupIndex * 330 + 110, y: -30, text: `depth ${depth}` });
      members.forEach((node, index) => {
        const column = index % 3;
        const row = Math.floor(index / 3);
        positions.set(node.id, {
          x: groupIndex * 330 + column * 86 + (stableHash(node.id) % 17),
          y: row * 48 + (stableHash(`${node.id}:y`) % 13),
        });
      });
    });
  } else {
    const groups = new Map();
    nodes.forEach((node) => {
      const key = state.model.mode === "binary"
        ? (node.local ? "local binaries" : "external/special binaries")
        : node.binary_display;
      if (!groups.has(key)) groups.set(key, []);
      groups.get(key).push(node);
    });
    const orderedGroups = [...groups.entries()].sort((left, right) =>
      right[1].length - left[1].length || left[0].localeCompare(right[0]));
    const groupRadius = Math.max(260, orderedGroups.length * 40);
    orderedGroups.forEach(([group, members], groupIndex) => {
      const groupAngle = Math.PI * 2 * groupIndex / Math.max(1, orderedGroups.length) - Math.PI / 2;
      const center = { x: Math.cos(groupAngle) * groupRadius, y: Math.sin(groupAngle) * groupRadius };
      state.groupLabels.push({ x: center.x, y: center.y - Math.max(34, Math.sqrt(members.length) * 15), text: group });
      members.sort((left, right) => right.centrality.pagerank - left.centrality.pagerank || left.id.localeCompare(right.id));
      members.forEach((node, index) => {
        const angle = index * Math.PI * (3 - Math.sqrt(5));
        const radius = 13 * Math.sqrt(index);
        positions.set(node.id, {
          x: center.x + Math.cos(angle) * radius,
          y: center.y + Math.sin(angle) * radius,
        });
      });
    });
  }
  state.positions = positions;
}

function relationshipThreshold() {
  const percentile = Number(elements.edgeStrength.value);
  if (!percentile || !state.model.edges.length) return 1;
  const weights = state.model.edges.map((edge) => edge.weight).sort((left, right) => left - right);
  return weights[Math.min(weights.length - 1, Math.floor(percentile / 100 * weights.length))];
}

function neighborhood(startId, edges, depth) {
  const visited = new Set([startId]);
  let frontier = new Set([startId]);
  for (let step = 0; step < depth; step += 1) {
    const next = new Set();
    edges.forEach((edge) => {
      if (frontier.has(edge.source) && !visited.has(edge.target)) next.add(edge.target);
      if (frontier.has(edge.target) && !visited.has(edge.source)) next.add(edge.source);
    });
    next.forEach((id) => visited.add(id));
    frontier = next;
  }
  return visited;
}

function updateVisibleGraph() {
  const query = elements.search.value.trim().toLowerCase();
  const threshold = relationshipThreshold();
  const eligibleEdges = state.model.edges.filter((edge) => edge.weight >= threshold);
  let visibleIds = new Set(state.model.nodes.map((node) => node.id));
  if (query) {
    const matches = new Set(
      state.model.nodes.filter((node) => node.searchText.includes(query)).map((node) => node.id),
    );
    visibleIds = new Set(matches);
    eligibleEdges.forEach((edge) => {
      if (matches.has(edge.source)) visibleIds.add(edge.target);
      if (matches.has(edge.target)) visibleIds.add(edge.source);
    });
  }
  if (state.selected && elements.focusDepth.value !== "all") {
    const focused = neighborhood(state.selected.id, eligibleEdges, Number(elements.focusDepth.value));
    visibleIds = new Set([...visibleIds].filter((id) => focused.has(id)));
  }
  state.visibleNodes = state.model.nodes.filter((node) => visibleIds.has(node.id));
  state.visibleEdges = eligibleEdges.filter((edge) =>
    visibleIds.has(edge.source) && visibleIds.has(edge.target));
  elements.empty.hidden = state.visibleNodes.length !== 0;
  elements.edgeStrengthLabel.textContent = Number(elements.edgeStrength.value)
    ? `P${elements.edgeStrength.value} · samples ≥ ${formatNumber(threshold)}` : "all edges";
  elements.status.textContent = `${formatNumber(state.visibleNodes.length)} nodes · ${formatNumber(state.visibleEdges.length)} edges · ${centralityMetricLabel()} sizing`;
  requestRender();
}

function resizeCanvas() {
  const rect = canvas.getBoundingClientRect();
  const ratio = window.devicePixelRatio || 1;
  canvas.width = Math.max(1, Math.round(rect.width * ratio));
  canvas.height = Math.max(1, Math.round(rect.height * ratio));
  context.setTransform(ratio, 0, 0, ratio, 0, 0);
  requestRender();
}

function screenPoint(position) {
  const rect = canvas.getBoundingClientRect();
  return {
    x: (position.x - state.camera.x) * state.camera.scale + rect.width / 2,
    y: (position.y - state.camera.y) * state.camera.scale + rect.height / 2,
  };
}

function worldPoint(clientX, clientY) {
  const rect = canvas.getBoundingClientRect();
  return {
    x: state.camera.x + (clientX - rect.left - rect.width / 2) / state.camera.scale,
    y: state.camera.y + (clientY - rect.top - rect.height / 2) / state.camera.scale,
  };
}

function nodeColor(node) {
  if (elements.colorMode.value === "origin") return originColor(node.origin);
  if (elements.colorMode.value === "centrality") {
    const score = centralityValue(node, "pagerank");
    return `hsl(${205 - score * 175} ${62 + score * 22}% ${52 + score * 13}%)`;
  }
  return binaryColor(node.binary_display || node.id);
}

function drawArrowHead(source, target, targetRadius, color, alpha) {
  const angle = Math.atan2(target.y - source.y, target.x - source.x);
  const tipX = target.x - Math.cos(angle) * (targetRadius + 2);
  const tipY = target.y - Math.sin(angle) * (targetRadius + 2);
  const size = 4.5;
  context.beginPath();
  context.moveTo(tipX, tipY);
  context.lineTo(tipX - Math.cos(angle - 0.55) * size, tipY - Math.sin(angle - 0.55) * size);
  context.lineTo(tipX - Math.cos(angle + 0.55) * size, tipY - Math.sin(angle + 0.55) * size);
  context.closePath();
  context.fillStyle = color;
  context.globalAlpha = alpha;
  context.fill();
}

function render() {
  state.renderPending = false;
  const rect = canvas.getBoundingClientRect();
  context.clearRect(0, 0, rect.width, rect.height);
  if (!state.model) return;
  const position = state.positions;
  const emphasized = state.emphasized;
  const selectedId = state.selected?.id;
  const nodeById = new Map(state.model.nodes.map((node) => [node.id, node]));
  const topCentral = new Set([...state.model.nodes]
    .sort((left, right) => right.centrality.pagerank - left.centrality.pagerank)
    .slice(0, 4).map((node) => node.id));

  state.groupLabels.forEach((label) => {
    const point = screenPoint(label);
    context.globalAlpha = 0.72;
    context.fillStyle = "#8fa6b5";
    context.font = "700 11px ui-monospace, monospace";
    context.textAlign = "center";
    context.fillText(label.text, point.x, point.y);
  });
  context.textAlign = "start";

  state.visibleEdges.forEach((edge) => {
    const sourcePosition = position.get(edge.source);
    const targetPosition = position.get(edge.target);
    if (!sourcePosition || !targetPosition) return;
    const source = screenPoint(sourcePosition);
    const target = screenPoint(targetPosition);
    const active = selectedId && (edge.source === selectedId || edge.target === selectedId)
      || emphasized.has(edge.source) && emphasized.has(edge.target);
    context.beginPath();
    context.moveTo(source.x, source.y);
    context.lineTo(target.x, target.y);
    const color = edgeColor(edge);
    const alpha = active ? 0.9 : Math.min(0.3, 0.05 + Math.log2(edge.weight + 1) * 0.028);
    context.strokeStyle = color;
    context.globalAlpha = alpha;
    context.lineWidth = active ? 1.8 : Math.min(1.5, 0.45 + Math.log2(edge.weight + 1) * 0.12);
    context.stroke();
    if (active || state.visibleEdges.length < 900 || state.camera.scale > 0.55) {
      const targetNode = nodeById.get(edge.target);
      drawArrowHead(
        source,
        target,
        nodeRadius(targetNode) * Math.max(0.55, Math.min(1.15, state.camera.scale)),
        color,
        alpha,
      );
    }
  });
  context.globalAlpha = 1;

  const showLabels = state.camera.scale > 0.95 && state.visibleNodes.length < 450;
  state.visibleNodes.forEach((node) => {
    const world = position.get(node.id);
    if (!world) return;
    const point = screenPoint(world);
    const radius = nodeRadius(node) * Math.max(0.55, Math.min(1.15, state.camera.scale));
    const selected = selectedId === node.id;
    const highlighted = selected || state.hovered === node.id || emphasized.has(node.id);
    context.beginPath();
    context.arc(point.x, point.y, radius, 0, Math.PI * 2);
    context.fillStyle = nodeColor(node);
    context.globalAlpha = selected ? 1 : highlighted ? 0.95 : 0.72;
    context.fill();
    if (highlighted) {
      context.strokeStyle = selected ? "#ffffff" : "#f4b860";
      context.lineWidth = 2;
      context.stroke();
    }
    if (showLabels || highlighted || topCentral.has(node.id)) {
      context.globalAlpha = highlighted ? 1 : 0.74;
      context.font = `${highlighted ? 700 : 500} 10px ui-monospace, monospace`;
      context.fillStyle = "#dce8ef";
      context.fillText(node.label, point.x + radius + 4, point.y + 3);
    }
  });
  context.globalAlpha = 1;
}

function requestRender() {
  if (state.renderPending) return;
  state.renderPending = true;
  requestAnimationFrame(render);
}

function fitGraph() {
  const visible = state.visibleNodes.length ? state.visibleNodes : state.model.nodes;
  if (!visible.length) return;
  const points = visible.map((node) => state.positions.get(node.id)).filter(Boolean);
  const minX = Math.min(...points.map((point) => point.x));
  const maxX = Math.max(...points.map((point) => point.x));
  const minY = Math.min(...points.map((point) => point.y));
  const maxY = Math.max(...points.map((point) => point.y));
  const rect = canvas.getBoundingClientRect();
  state.camera.x = (minX + maxX) / 2;
  state.camera.y = (minY + maxY) / 2;
  state.camera.scale = Math.max(0.08, Math.min(2.2,
    Math.min((rect.width - 90) / Math.max(80, maxX - minX),
      (rect.height - 90) / Math.max(80, maxY - minY))));
  requestRender();
}

function hitTest(clientX, clientY) {
  const rect = canvas.getBoundingClientRect();
  const x = clientX - rect.left;
  const y = clientY - rect.top;
  let best = null;
  let bestDistance = Infinity;
  state.visibleNodes.forEach((node) => {
    const point = screenPoint(state.positions.get(node.id));
    const distance = Math.hypot(point.x - x, point.y - y);
    if (distance < Math.max(10, nodeRadius(node) * state.camera.scale + 4) && distance < bestDistance) {
      best = node;
      bestDistance = distance;
    }
  });
  return best;
}

function createElement(tag, className, text) {
  const element = document.createElement(tag);
  if (className) element.className = className;
  if (text !== undefined) element.textContent = text;
  return element;
}

function addBadges(container, values) {
  values.filter((value) => value?.text).forEach((value) => {
    container.append(createElement("span", `badge ${value.kind || ""}`, value.text));
  });
}

function addMetricGrid(container, metrics) {
  const grid = createElement("div", "detail-grid");
  metrics.forEach(([label, value]) => {
    const box = document.createElement("div");
    box.append(createElement("strong", "", typeof value === "string" ? value : formatNumber(value)));
    box.append(createElement("span", "", label));
    grid.append(box);
  });
  container.append(grid);
}

function addList(container, title, values, formatter = (value) => String(value)) {
  if (!values?.length) return;
  container.append(createElement("h3", "", title));
  const list = createElement("ul", "detail-list");
  values.forEach((value) => list.append(createElement("li", "", formatter(value))));
  container.append(list);
}

function stackText(item) {
  return item.frames.map((frame) => `${frame.symbol} (${frame.binary})`).join(" → ");
}

function showFunctionDetails(node) {
  const container = elements.details;
  container.replaceChildren();
  container.append(createElement("div", "path", node.symbol));
  const badges = createElement("div", "badges");
  addBadges(badges, [
    { text: node.binary_display },
    { text: node.origin, kind: node.origin === "local" ? "good" : node.origin === "system" ? "warn" : "" },
    { text: node.local ? "repo-local" : "external" },
    { text: node.primary_executable ? "primary binary" : "" },
  ]);
  container.append(badges);
  addMetricGrid(container, [
    ["inclusive samples", node.metrics.inclusive_samples],
    ["self samples", node.metrics.self_samples],
    ["root samples", node.metrics.root_samples],
    ["inclusive share", formatPercent(node.sample_percent)],
    ["self share", formatPercent(node.self_percent)],
    ["mean depth", node.metrics.mean_depth.toFixed(2)],
    ["max depth", node.metrics.max_depth],
    ["PageRank ppm", Math.round(node.centrality.pagerank * 1_000_000)],
    ["degree", node.centrality.degree],
    ["fan-in", node.centrality.fan_in],
    ["fan-out", node.centrality.fan_out],
  ]);
  const incoming = state.model.edges.filter((edge) => edge.target === node.id)
    .sort((left, right) => right.weight - left.weight).slice(0, 30);
  const outgoing = state.model.edges.filter((edge) => edge.source === node.id)
    .sort((left, right) => right.weight - left.weight).slice(0, 30);
  addList(container, "Incoming call relationships", incoming,
    (edge) => `${edge.source} → this · ${formatNumber(edge.weight)} samples`);
  addList(container, "Outgoing call relationships", outgoing,
    (edge) => `this → ${edge.target} · ${formatNumber(edge.weight)} samples`);
  const hotStacks = (state.model.mode === "local" ? state.payload.local_top_stacks : state.payload.top_stacks)
    .filter((item) => item.node_ids.includes(node.id))
    .slice(0, 10);
  addList(container, "Representative hot stacks", hotStacks,
    (item) => `${formatNumber(item.sample_count)} samples · ${stackText(item)}`);
}

function showBinaryDetails(node) {
  const container = elements.details;
  container.replaceChildren();
  container.append(createElement("div", "path", node.path));
  const badges = createElement("div", "badges");
  addBadges(badges, [
    { text: node.origin, kind: node.local ? "good" : node.origin === "system" ? "warn" : "" },
    { text: node.local ? "repo-local" : "external" },
    { text: node.primary_executable ? "primary binary" : "" },
  ]);
  container.append(badges);
  addMetricGrid(container, [
    ["inclusive samples", node.metrics.inclusive_samples],
    ["self samples", node.metrics.self_samples],
    ["root samples", node.metrics.root_samples],
    ["inclusive share", formatPercent(node.sample_percent)],
    ["build id", node.build_id || "-"],
    ["PageRank ppm", Math.round(node.centrality.pagerank * 1_000_000)],
  ]);
  const connected = state.model.edges.filter((edge) => edge.source === node.id || edge.target === node.id);
  addList(container, "Binary relationships", connected.sort((left, right) => right.weight - left.weight).slice(0, 40),
    (edge) => `${edge.source} → ${edge.target} · ${formatNumber(edge.weight)} samples`);
  const members = state.payload.nodes
    .filter((item) => item.binary_display === node.path)
    .sort((left, right) => right.inclusive_samples - left.inclusive_samples)
    .slice(0, 20);
  addList(container, "Hottest functions in this binary", members,
    (item) => `${item.symbol} · inclusive ${formatNumber(item.inclusive_samples)} · self ${formatNumber(item.self_samples)}`);
}

function selectNode(node, center = false) {
  state.selected = node;
  state.emphasized = new Set([node.id]);
  if (center) {
    const position = state.positions.get(node.id);
    if (position) {
      state.camera.x = position.x;
      state.camera.y = position.y;
      state.camera.scale = Math.max(state.camera.scale, 0.8);
    }
  }
  if (state.model.mode === "binary") showBinaryDetails(node);
  else showFunctionDetails(node);
  updateVisibleGraph();
  if (elements.focusDepth.value !== "all") fitGraph();
  else requestRender();
}

function clearSelection(refresh = true) {
  state.selected = null;
  state.emphasized.clear();
  elements.tooltip.hidden = true;
  elements.details.replaceChildren(createElement("p", "empty-copy",
    "Select a node or review queue item to inspect runtime evidence and weighted relationships."));
  if (refresh && state.model) {
    updateVisibleGraph();
    fitGraph();
  } else {
    requestRender();
  }
}

const findingDefinitions = {
  stacks: { label: "Hot stacks", key: "top_stacks" },
  local: { label: "Local stacks", key: "local_top_stacks" },
  cross: { label: "Cross-binary", key: "cross_binary_edges" },
  roots: { label: "Hot roots", key: "hot_roots" },
};

function findingItems(type) {
  if (type === "stacks") return state.payload.top_stacks;
  if (type === "local") return state.payload.local_top_stacks;
  return state.payload.findings[findingDefinitions[type].key] || [];
}

function findingText(type, finding) {
  if (type === "stacks" || type === "local") {
    return [stackText(finding), `${formatNumber(finding.sample_count)} samples`];
  }
  if (type === "cross") {
    return [`${finding.source_binary} → ${finding.target_binary}`, `${formatNumber(finding.samples)} samples · ${formatNumber(finding.unique_stacks)} stacks`];
  }
  return [`${finding.symbol}`, `${finding.binary} · ${formatNumber(finding.root_samples)} root samples`];
}

function renderFindings() {
  elements.findingTabs.replaceChildren();
  Object.entries(findingDefinitions).forEach(([type, definition]) => {
    const count = findingItems(type).length;
    const button = createElement("button", type === state.finding ? "active" : "", `${definition.label} · ${count}`);
    button.type = "button";
    button.setAttribute("role", "tab");
    button.setAttribute("aria-selected", String(type === state.finding));
    button.addEventListener("click", () => { state.finding = type; renderFindings(); });
    elements.findingTabs.append(button);
  });
  elements.findingList.replaceChildren();
  const findings = findingItems(state.finding);
  if (!findings.length) {
    elements.findingList.append(createElement("p", "empty-copy", "No findings in this queue."));
    return;
  }
  findings.forEach((finding) => {
    const [primary, secondary] = findingText(state.finding, finding);
    const button = createElement("button", "finding-item", primary);
    button.type = "button";
    button.append(createElement("small", "", secondary));
    button.addEventListener("click", () => {
      if (state.finding === "cross") {
        if (state.model.mode !== "binary") setMode("binary");
        const node = state.model.nodes.find((candidate) => candidate.id === finding.source_binary);
        if (node) selectNode(node, true);
        state.emphasized = new Set([finding.source_binary, finding.target_binary]);
        requestRender();
        return;
      }
      if (state.finding === "roots") {
        if (state.model.mode === "binary") setMode("function");
        const node = state.model.nodes.find((candidate) => candidate.id === finding.id);
        if (node) selectNode(node, true);
        return;
      }
      const mode = state.finding === "local" ? "local" : "function";
      if (state.model.mode !== mode) setMode(mode);
      state.emphasized = new Set(finding.node_ids);
      const node = state.model.nodes.find((candidate) => candidate.id === finding.node_ids[0]);
      if (node) selectNode(node, true);
      state.emphasized = new Set(finding.node_ids);
      requestRender();
    });
    elements.findingList.append(button);
  });
}

function renderOverview() {
  const summary = state.payload.summary;
  const metrics = [
    [summary.samples, "samples"],
    [summary.unique_stacks, "unique stacks"],
    [summary.frames, "function nodes"],
    [summary.local_frames, "local functions"],
    [summary.binary_edges, "binary edges"],
    [summary.cross_binary_edges, "cross-binary"],
  ];
  const template = document.querySelector("#metric-template");
  elements.metrics.replaceChildren();
  metrics.forEach(([value, label]) => {
    const fragment = template.content.cloneNode(true);
    fragment.querySelector("strong").textContent = formatNumber(value);
    fragment.querySelector("span").textContent = label;
    elements.metrics.append(fragment);
  });
}

function renderCentralityList() {
  const metric = elements.sizeMetric.value;
  const nodes = [...state.model.nodes]
    .sort((left, right) => centralityRawValue(right, metric) - centralityRawValue(left, metric)
      || left.id.localeCompare(right.id))
    .slice(0, 10);
  elements.centralityList.replaceChildren();
  nodes.forEach((node, index) => {
    const button = createElement("button", "centrality-item");
    button.type = "button";
    button.style.setProperty("--score", `${Math.round(centralityValue(node, metric) * 100)}%`);
    button.append(createElement("span", "centrality-rank", `#${index + 1}`));
    button.append(createElement("span", "centrality-name", node.label));
    const raw = centralityRawValue(node, metric);
    const score = metric === "pagerank" ? `${Math.round(raw * 1_000_000)} ppm` : formatNumber(raw);
    button.append(createElement("span", "centrality-score", score));
    button.title = `${node.id} · ${centralityMetricLabel(metric)} ${score}`;
    button.addEventListener("click", () => selectNode(node, true));
    elements.centralityList.append(button);
  });
}

function setMode(mode) {
  state.model = normalizeModel(mode);
  elements.viewMode.value = mode;
  elements.caption.textContent = state.model.title;
  clearSelection(false);
  layoutModel();
  updateVisibleGraph();
  renderCentralityList();
  fitGraph();
}

function showTooltip(node, event) {
  if (!node) {
    elements.tooltip.hidden = true;
    return;
  }
  const panelRect = canvas.parentElement.getBoundingClientRect();
  elements.tooltip.replaceChildren(
    createElement("strong", "", node.label),
    createElement("span", "", `${node.binary_display || node.path || node.id} · inclusive ${formatNumber(node.metrics.inclusive_samples)} · self ${formatNumber(node.metrics.self_samples)}`),
  );
  elements.tooltip.hidden = false;
  const left = Math.min(panelRect.width - 315, event.clientX - panelRect.left + 14);
  const top = Math.min(panelRect.height - 70, event.clientY - panelRect.top + 14);
  elements.tooltip.style.left = `${Math.max(8, left)}px`;
  elements.tooltip.style.top = `${Math.max(52, top)}px`;
}

function bindEvents() {
  elements.viewMode.addEventListener("change", () => setMode(elements.viewMode.value));
  elements.layoutMode.addEventListener("change", () => {
    layoutModel();
    fitGraph();
  });
  elements.sizeMetric.addEventListener("change", () => {
    renderCentralityList();
    updateVisibleGraph();
  });
  elements.colorMode.addEventListener("change", requestRender);
  elements.focusDepth.addEventListener("change", () => {
    updateVisibleGraph();
    fitGraph();
  });
  elements.search.addEventListener("input", updateVisibleGraph);
  elements.edgeStrength.addEventListener("input", updateVisibleGraph);
  elements.fit.addEventListener("click", fitGraph);
  elements.clear.addEventListener("click", clearSelection);
  new ResizeObserver(resizeCanvas).observe(canvas);

  canvas.addEventListener("pointerdown", (event) => {
    canvas.setPointerCapture(event.pointerId);
    state.dragging = {
      startX: event.clientX,
      startY: event.clientY,
      cameraX: state.camera.x,
      cameraY: state.camera.y,
      moved: false,
    };
    elements.tooltip.hidden = true;
    canvas.classList.add("dragging");
  });
  canvas.addEventListener("pointermove", (event) => {
    if (state.dragging) {
      const dx = event.clientX - state.dragging.startX;
      const dy = event.clientY - state.dragging.startY;
      if (Math.hypot(dx, dy) > 3) state.dragging.moved = true;
      state.camera.x = state.dragging.cameraX - dx / state.camera.scale;
      state.camera.y = state.dragging.cameraY - dy / state.camera.scale;
      requestRender();
    } else {
      const hovered = hitTest(event.clientX, event.clientY);
      state.hovered = hovered?.id || null;
      canvas.style.cursor = hovered ? "pointer" : "grab";
      showTooltip(hovered, event);
      requestRender();
    }
  });
  canvas.addEventListener("pointerleave", () => {
    state.hovered = null;
    elements.tooltip.hidden = true;
    requestRender();
  });
  canvas.addEventListener("pointerup", (event) => {
    if (state.dragging && !state.dragging.moved) {
      const node = hitTest(event.clientX, event.clientY);
      if (node) selectNode(node);
    }
    state.dragging = null;
    canvas.classList.remove("dragging");
  });
  canvas.addEventListener("wheel", (event) => {
    event.preventDefault();
    const before = worldPoint(event.clientX, event.clientY);
    state.camera.scale = Math.max(0.05, Math.min(5, state.camera.scale * Math.exp(-event.deltaY * 0.0012)));
    const after = worldPoint(event.clientX, event.clientY);
    state.camera.x += before.x - after.x;
    state.camera.y += before.y - after.y;
    requestRender();
  }, { passive: false });
}

async function start() {
  try {
    const response = await fetch(DATA_URL);
    if (!response.ok) throw new Error(`${response.status} ${response.statusText}`);
    const payload = await response.json();
    if (payload.schema !== "jcut_runtime_hierarchy_viewer_v1") {
      throw new Error(`unsupported viewer schema: ${payload.schema}`);
    }
    state.payload = payload;
    const generated = new Date(payload.generated_at).toLocaleString();
    const commit = payload.freshness.git_commit ? payload.freshness.git_commit.slice(0, 10) : "no commit";
    elements.freshness.textContent = `${generated} · ${commit}${payload.freshness.git_dirty ? " · dirty workspace" : ""}`;
    elements.freshness.classList.add("current");
    renderOverview();
    renderFindings();
    bindEvents();
    setMode("function");
    document.body.dataset.viewerReady = "true";
    document.body.dataset.nodeCount = String(state.model.nodes.length);
    window.__runtimeHierarchyViewerReady = true;
  } catch (error) {
    const message = location.protocol === "file:"
      ? "This viewer must be served over HTTP. Run: python3 scripts/serve_runtime_hierarchy.py"
      : `Unable to load ${DATA_URL}: ${error.message}`;
    document.querySelector(".app-shell").replaceChildren(createElement("div", "error-banner", message));
    window.__runtimeHierarchyViewerError = message;
  }
}

start();
