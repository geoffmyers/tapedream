// Host over the JUCE WebView parameter relays: filled in by Task 19 (the Audio Unit).
function notInPlugin() {
  throw new Error('not running inside the plugin');
}

export function createJuceHost() {
  return {
    setParam: notInPlugin,
    getParam: notInPlugin,
    onParamChange: notInPlugin,
    beginGesture: notInPlugin,
    endGesture: notInPlugin,
    noteOn: notInPlugin,
    noteOff: notInPlugin,
    cc: notInPlugin,
    bend: notInPlugin,
    pressure: notInPlugin,
    meters: notInPlugin,
    loadPreset: notInPlugin,
    savePreset: notInPlugin,
  };
}
