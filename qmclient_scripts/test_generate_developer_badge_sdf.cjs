const assert = require('node:assert/strict');
const test = require('node:test');
const { layerSvg, LAYERS } = require('./generate_developer_badge_sdf.cjs');

test('两张距离场各自只使用对应路径，不混入底板或其他图形', () => {
    const source = '<svg><path id="background" d="M0 0H16V16Z"/><path id="developer-wordmark" d="M100 24H138V70Z" fill="#392D3F"/><g opacity="0.55"><path id="developer-icon" d="M34 36L46 48L34 60" stroke="#57415A"/></g></svg>';
    const wordmark = layerSvg(source, LAYERS[0]);
    const icon = layerSvg(source, LAYERS[1]);
    assert.ok(wordmark.includes('viewBox="22 -8 40 40"'));
    assert.ok(icon.includes('viewBox="2 0 24 24"'));
    assert.ok(wordmark.includes('d="M100 24H138V70Z"'));
    assert.ok(!wordmark.includes('id="developer-icon"'));
    assert.ok(!wordmark.includes('id="background"'));
    assert.ok(icon.includes('d="M34 36L46 48L34 60"'));
    assert.ok(!icon.includes('id="developer-wordmark"'));
    // 半透明由 GPU 应用一次，不能提前削弱距离场的轮廓掩码。
    assert.ok(!icon.includes('opacity='));
    assert.ok(icon.includes('transform="scale(0.25)"'));
});

test('缺少或重复的字形路径明确失败', () => {
    assert.throws(() => layerSvg('<svg/>', LAYERS[0]));
    const duplicate = '<path id="developer-wordmark" d="M0 0H1V1Z"/>';
    assert.throws(() => layerSvg(`<svg>${duplicate}${duplicate}</svg>`, LAYERS[0]));
});
