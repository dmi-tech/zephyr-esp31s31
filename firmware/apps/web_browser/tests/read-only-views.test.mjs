import assert from 'node:assert/strict';
import { test } from 'node:test';
import { build } from 'esbuild';

globalThis.window = { location: { protocol: 'http:', host: 'fixture.invalid' },
  matchMedia: () => ({ matches: false }) };
const bundled = await build({
  stdin: { contents: `export {ConnectedDevice} from './src/views/connected-device';
    export {default as FirmwareUpdate} from './src/views/firmware-update';
    export {DeviceConfiguration} from './src/views/device-configuration';
    export {default as GatewayConfig} from './src/views/gateway-config';
    export {About} from './src/views/about';
    export {default as LogsAndReports} from './src/views/logs-and-reports';`,
    resolveDir: new URL('..', import.meta.url).pathname, loader: 'tsx' },
  bundle: true, format: 'esm', platform: 'node', write: false,
  jsx: 'automatic', jsxImportSource: 'preact',
  alias: { react: 'preact/compat', 'react-dom': 'preact/compat' },
  plugins: [{ name: 'isolated-view-inputs', setup(builder) {
    builder.onResolve({ filter: /^preact\/hooks$/ }, () => ({ path: 'hooks', namespace: 'test' }));
    builder.onLoad({ filter: /.*/, namespace: 'test' }, () => ({ contents: `
      export const useState=v=>[typeof v==='function'?v():v,()=>{}];
      export const useEffect=()=>{}; export const useLayoutEffect=()=>{};
      export const useRef=v=>({current:v}); export const useMemo=f=>f();
      export const useCallback=f=>f; export const useContext=()=>({});
      export const useReducer=(f,v)=>[v,()=>{}]; export const useImperativeHandle=()=>{};
      export const useDebugValue=()=>{}; export const useId=()=>"fixture-id";` }));
    builder.onLoad({ filter: /useBoardStatus\.ts$/ }, () => ({ contents:
      'export const useBoardStatus=()=>globalThis.__boardAccess;', loader: 'ts' }));
  } }],
});
const views = await import(`data:text/javascript;base64,${Buffer.from(bundled.outputFiles[0].text).toString('base64')}`);
const walk = (node) => {
  if (node == null || typeof node === 'boolean') return [];
  if (Array.isArray(node)) return node.flatMap(walk);
  if (typeof node !== 'object') return [String(node)];
  if (typeof node.type === 'function') return walk(node.type(node.props));
  return [node, ...walk(node.props?.children)];
};
const render = (component, props = {}, access = {}) => {
  globalThis.__boardAccess = { status: {firmware_version:'1.0.0', capabilities: {
    read_only:true, wifi_configuration:'protected-setup', firmware_update:'otafleet-console'}},
    readOnly:true, loading:false, error:null, ...access };
  const nodes = walk(component(props));
  return { nodes, text: nodes.filter(n => typeof n === 'string').join(' ') };
};

test('read-only Wi-Fi view contains protected setup guidance and no password form', () => {
  const { nodes, text } = render(views.ConnectedDevice);
  assert.match(text, /BOOT.*3 seconds/);
  assert.match(text, /exact HTTPS address.*setup card/);
  assert.equal(nodes.some(n => n.type === 'input' && n.props.type === 'password'), false);
});

test('read-only firmware view names the authoritative OTA workflow, not a fake upload', () => {
  const { nodes, text } = render(views.FirmwareUpdate);
  assert.match(text, /OTAFleet Console/);
  assert.match(text, /1\.0\.0/);
  assert.doesNotMatch(text, /2\.0\.0|3\.0\.0/);
  assert.equal(nodes.some(n => n.type === 'input' && n.props.type === 'file'), false);
});

test('read-only configuration views expose no writable controls', () => {
  const device = render(views.DeviceConfiguration);
  assert.match(device.text, /[Rr]ead.only/);
  assert.equal(device.nodes.some(n => n.type === 'button' && n.props.disabled), true);
  assert.equal(device.nodes.some(n => n.type === 'input'), false);

  const gateway = render(views.GatewayConfig);
  assert.match(gateway.text, /[Rr]ead.only/);
  assert.equal(gateway.nodes.some(n => n.type === 'button'), false);
  assert.equal(gateway.nodes.some(n => n.type === 'input'), false);
});

test('capability load failure never exposes Wi-Fi credentials form', () => {
  const { nodes, text } = render(views.ConnectedDevice, {}, {status:null, error:'Unavailable'});
  assert.match(text, /Unavailable/);
  assert.equal(nodes.some(n => n.type === 'input' && n.props.type === 'password'), false);
});

test('loading status never exposes a password form or firmware upload', () => {
  for (const view of [views.ConnectedDevice, views.FirmwareUpdate]) {
    const { nodes } = render(view, {}, {status:null, loading:true});
    assert.equal(nodes.some(n => n.type === 'input' &&
      ['password', 'file'].includes(n.props.type)), false);
  }
});

test('legacy Wi-Fi status is rendered as read-only rather than exposing a credential form', () => {
  const { nodes, text } = render(views.ConnectedDevice, {}, {
    status:{status:'ok'}, loading:false, readOnly:true,
  });
  assert.match(text, /exact HTTPS address.*setup card/);
  assert.equal(nodes.some(n => n.type === 'input' && n.props.type === 'password'), false);
});

test('read-only About uses the reported firmware version without claiming it is the latest', () => {
  const {text} = render(views.About);
  assert.match(text, /1\.0\.0/);
  assert.doesNotMatch(text, /25\.11\.12|latest version/);
});

test('read-only logs do not offer inert update or download actions', () => {
  const {nodes, text} = render(views.LogsAndReports);
  assert.match(text, /[Uu]navailable/);
  const actions = nodes.filter(n => n.type === 'button');
  assert.equal(actions.length > 0, true);
  assert.equal(actions.every(n => n.props.disabled), true);
});
