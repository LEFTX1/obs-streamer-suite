// AUTO-GENERATED from shared/design-spec.json by scripts/sync_design.py — DO NOT EDIT MANUALLY.
(function (root) {
  'use strict';
  var SPEC = {
  "version": "5.0.0",
  "hrTiers": {
    "low": {
      "accent": "#38bdf8",
      "camC1": "#38bdf8",
      "camC2": "#818cf8",
      "barC1": "#38bdf8",
      "barC2": "#38bdf8",
      "barBorder": "#bae6fd",
      "glowBonus": 8,
      "camSpeedSec": 4.4,
      "auraRotSpeed": 12.0,
      "moteSpeed": 1.0,
      "tierName": "冷静蓝"
    },
    "mid": {
      "accent": "#e879f9",
      "camC1": "#e879f9",
      "camC2": "#ff4d6d",
      "barC1": "#f472b6",
      "barC2": "#e879f9",
      "barBorder": "#fae8ff",
      "glowBonus": 18,
      "camSpeedSec": 2.8,
      "auraRotSpeed": 18.0,
      "moteSpeed": 1.8,
      "tierName": "升温紫"
    },
    "high": {
      "accent": "#ff3b6b",
      "camC1": "#ff2e4c",
      "camC2": "#ff8a00",
      "barC1": "#ff4655",
      "barC2": "#f43f5e",
      "barBorder": "#ffe4e6",
      "glowBonus": 28,
      "camSpeedSec": 1.6,
      "auraRotSpeed": 28.0,
      "moteSpeed": 2.8,
      "tierName": "爆表红"
    }
  },
  "materials": {
    "obsidianTop": "#141d30",
    "obsidianMid": "#080d18",
    "obsidianBot": "#040710",
    "shadowColor": "#02050c",
    "skirtColor": "#02040c",
    "casingColor": "#03060e",
    "specHighlightAlphaIdle": 0.18,
    "specHighlightAlphaActive": 0.54,
    "bottomReliefAlpha": 0.46,
    "pressSinkPx": 2.2,
    "skirtDropPx": 2.5,
    "shadowDropPx": 3.4,
    "keyChamferPx": 4.2,
    "innerChamferPx": 3.2
  },
  "input": {
    "keyUnit": 42,
    "keyHeight": 36,
    "keyGap": 4,
    "modWidth": 60,
    "mouseBodyMaxOpacity": 50,
    "layouts": {
      "wasd-minimal": [
        [
          {
            "spacerW": 60
          },
          {
            "code": "Q",
            "label": "Q",
            "w": 42
          },
          {
            "code": "W",
            "label": "W",
            "w": 42
          },
          {
            "code": "E",
            "label": "E",
            "w": 42
          }
        ],
        [
          {
            "code": "LSHIFT",
            "label": "SHIFT",
            "w": 60,
            "fs": 11.5
          },
          {
            "code": "A",
            "label": "A",
            "w": 42
          },
          {
            "code": "S",
            "label": "S",
            "w": 42
          },
          {
            "code": "D",
            "label": "D",
            "w": 42
          }
        ],
        [
          {
            "code": "LCTRL",
            "label": "CTRL",
            "w": 60,
            "fs": 11.5
          },
          {
            "code": "SPACE",
            "label": "",
            "isSpace": true,
            "w": 134
          }
        ]
      ],
      "ultra-slim": [
        [
          {
            "code": "LSHIFT",
            "label": "SHIFT",
            "w": 60,
            "fs": 11.5
          },
          {
            "code": "Q",
            "label": "Q",
            "w": 42
          },
          {
            "code": "W",
            "label": "W",
            "w": 42
          },
          {
            "code": "E",
            "label": "E",
            "w": 42
          }
        ],
        [
          {
            "code": "LCTRL",
            "label": "CTRL",
            "w": 60,
            "fs": 11.5
          },
          {
            "code": "A",
            "label": "A",
            "w": 42
          },
          {
            "code": "S",
            "label": "S",
            "w": 42
          },
          {
            "code": "D",
            "label": "D",
            "w": 42
          }
        ]
      ],
      "ow-combat": [
        [
          {
            "spacerW": 60
          },
          {
            "code": "1",
            "label": "1",
            "w": 42
          },
          {
            "code": "2",
            "label": "2",
            "w": 42
          },
          {
            "code": "3",
            "label": "3",
            "w": 42
          },
          {
            "code": "V",
            "label": "V",
            "w": 42
          }
        ],
        [
          {
            "code": "TAB",
            "label": "TAB",
            "w": 60,
            "fs": 11.5
          },
          {
            "code": "Q",
            "label": "Q",
            "w": 42
          },
          {
            "code": "W",
            "label": "W",
            "w": 42
          },
          {
            "code": "E",
            "label": "E",
            "w": 42
          },
          {
            "code": "R",
            "label": "R",
            "w": 42
          }
        ],
        [
          {
            "code": "LSHIFT",
            "label": "SHIFT",
            "w": 60,
            "fs": 11.5
          },
          {
            "code": "A",
            "label": "A",
            "w": 42
          },
          {
            "code": "S",
            "label": "S",
            "w": 42
          },
          {
            "code": "D",
            "label": "D",
            "w": 42
          },
          {
            "code": "F",
            "label": "F",
            "w": 42
          }
        ],
        [
          {
            "code": "LCTRL",
            "label": "CTRL",
            "w": 60,
            "fs": 11.5
          },
          {
            "code": "LALT",
            "label": "ALT",
            "w": 42,
            "fs": 11.5
          },
          {
            "code": "SPACE",
            "label": "",
            "isSpace": true,
            "w": 88
          },
          {
            "code": "C",
            "label": "C",
            "w": 42
          }
        ]
      ],
      "moba-skill": [
        [
          {
            "spacerW": 60
          },
          {
            "code": "1",
            "label": "1",
            "w": 42
          },
          {
            "code": "2",
            "label": "2",
            "w": 42
          },
          {
            "code": "3",
            "label": "3",
            "w": 42
          },
          {
            "code": "4",
            "label": "4",
            "w": 42
          }
        ],
        [
          {
            "spacerW": 60
          },
          {
            "code": "Q",
            "label": "Q",
            "w": 42
          },
          {
            "code": "W",
            "label": "W",
            "w": 42
          },
          {
            "code": "E",
            "label": "E",
            "w": 42
          },
          {
            "code": "R",
            "label": "R",
            "w": 42
          }
        ],
        [
          {
            "code": "LSHIFT",
            "label": "SHIFT",
            "w": 60,
            "fs": 11.5
          },
          {
            "code": "D",
            "label": "D",
            "w": 42
          },
          {
            "code": "F",
            "label": "F",
            "w": 42
          },
          {
            "code": "SPACE",
            "label": "",
            "isSpace": true,
            "w": 88
          }
        ]
      ],
      "compact-keys": [
        [
          {
            "spacerW": 60
          },
          {
            "code": "Q",
            "label": "Q",
            "w": 42
          },
          {
            "code": "W",
            "label": "W",
            "w": 42
          },
          {
            "code": "E",
            "label": "E",
            "w": 42
          }
        ],
        [
          {
            "code": "LSHIFT",
            "label": "SHIFT",
            "w": 60,
            "fs": 11.5
          },
          {
            "code": "A",
            "label": "A",
            "w": 42
          },
          {
            "code": "S",
            "label": "S",
            "w": 42
          },
          {
            "code": "D",
            "label": "D",
            "w": 42
          }
        ],
        [
          {
            "code": "LCTRL",
            "label": "CTRL",
            "w": 60,
            "fs": 11.5
          },
          {
            "code": "SPACE",
            "label": "",
            "isSpace": true,
            "w": 134
          }
        ]
      ]
    },
    "themes": {
      "cyber-outline": {
        "label": "白框极简",
        "accent": "#38bdf8",
        "pressBg": "#ffffff",
        "pressColor": "#07101d",
        "idleRgb": "4, 8, 16",
        "idleFg": "#ffffff",
        "idleStroke": "rgba(255, 255, 255, 0.96)"
      },
      "neon-purple": {
        "label": "暮蝶霓虹",
        "accent": "#c084fc",
        "pressBg": "#a855f7",
        "pressColor": "#ffffff",
        "idleRgb": "22, 10, 42",
        "idleFg": "#f3e8ff",
        "idleStroke": "#d8b4fe"
      },
      "yt-red": {
        "label": "热血红",
        "accent": "#ff2e55",
        "pressBg": "#ff0033",
        "pressColor": "#ffffff",
        "idleRgb": "22, 8, 12",
        "idleFg": "#fff1f2",
        "idleStroke": "#fda4af"
      },
      "val-cyan": {
        "label": "冰蓝特工",
        "accent": "#22d3ee",
        "pressBg": "#06b6d4",
        "pressColor": "#04121d",
        "idleRgb": "6, 20, 32",
        "idleFg": "#e0f2fe",
        "idleStroke": "#67e8f9"
      },
      "glass-dark": {
        "label": "暗黑磨砂",
        "accent": "#e2e8f0",
        "pressBg": "#f8fafc",
        "pressColor": "#0f172a",
        "idleRgb": "12, 18, 30",
        "idleFg": "#e2e8f0",
        "idleStroke": "rgba(203, 213, 225, 0.78)"
      }
    },
    "mousePaths": {
      "pM5": "M 14.5,60 C 11.2,60 10.5,62.5 10.5,65.5 L 10.5,79 C 10.5,81.5 11.8,82.5 14.5,82.5 L 15.5,82.5 L 15.5,60 Z",
      "pM4": "M 14.5,86 C 11.8,86 10.5,87.2 10.5,89.5 L 10.5,103.5 C 10.5,106.5 11.4,108.5 14.5,108.5 L 15.5,108.5 L 15.5,86 Z",
      "pM1": "M 18.5,58 C 18.5,22 31,8.5 51.5,8.5 L 51.5,17.5 C 47.5,20 47.5,48 51.5,50.5 L 51.5,59.5 C 40,59.5 27,59 18.5,58 Z",
      "pM2": "M 60.5,8.5 C 81,8.5 93.5,22 93.5,58 C 85,59 72,59.5 60.5,59.5 L 60.5,50.5 C 64.5,48 64.5,20 60.5,17.5 Z",
      "pBody": "M 18.5,62.5 C 34,64 78,64 93.5,62.5 C 94.5,92 93.5,118 87,137 C 81.5,149 70,152.5 56,152.5 C 42,152.5 30.5,149 25,137 C 18.5,118 17.5,92 18.5,62.5 Z",
      "pPalmSeam": "M 29,77 C 42,85 70,85 83,77",
      "shoulderLeft": [
        24,
        18,
        46,
        11
      ],
      "shoulderRight": [
        66,
        11,
        88,
        18
      ],
      "opticalCenter": [
        56,
        114
      ]
    }
  },
  "cam": {
    "presets": {
      "yt-red": {
        "label": "油管红",
        "c1": "#ff0033",
        "c2": "#ff4d6d",
        "corner": "chamfer",
        "thick": 6,
        "cornerSize": 18,
        "glow": 70,
        "showLive": true,
        "showBar": true,
        "showBrackets": true,
        "tag": "GAMING LIVE"
      },
      "yt-gold": {
        "label": "尊享金",
        "c1": "#fbbf24",
        "c2": "#fde68a",
        "corner": "chamfer",
        "thick": 5,
        "cornerSize": 16,
        "glow": 55,
        "showLive": true,
        "showBar": true,
        "showBrackets": true,
        "tag": "CREATOR CAM"
      },
      "val-clove": {
        "label": "暮蝶紫蓝",
        "c1": "#e879f9",
        "c2": "#38bdf8",
        "corner": "chamfer",
        "thick": 6,
        "cornerSize": 20,
        "glow": 78,
        "showLive": true,
        "showBar": true,
        "showBrackets": true,
        "tag": "CLOVE // LIVE"
      },
      "minimal": {
        "label": "极简细框",
        "c1": "#ff0033",
        "c2": "#f8fafc",
        "corner": "round",
        "thick": 3,
        "cornerSize": 12,
        "glow": 35,
        "showLive": true,
        "showBar": false,
        "showBrackets": true,
        "tag": ""
      }
    },
    "defaults": {
      "main": {
        "preset": "yt-red",
        "w": 640,
        "h": 360,
        "corner": "chamfer",
        "thick": 6.0,
        "cornerSize": 18,
        "glow": 70,
        "c1": "#ff0033",
        "c2": "#ff4d6d",
        "showLive": true,
        "showBar": true,
        "showBrackets": true,
        "bpmSync": false,
        "tag": "GAMING LIVE",
        "badgePos": "tl",
        "inputPulse": false
      },
      "hand": {
        "preset": "val-clove",
        "w": 380,
        "h": 285,
        "corner": "chamfer",
        "thick": 4.5,
        "cornerSize": 14,
        "glow": 60,
        "c1": "#38bdf8",
        "c2": "#e879f9",
        "showLive": true,
        "showBar": false,
        "showBrackets": true,
        "bpmSync": false,
        "tag": "HANDCAM",
        "badgePos": "tl",
        "inputPulse": true
      }
    },
    "haloLayers": [
      [
        28.0,
        0.07
      ],
      [
        15.0,
        0.15
      ],
      [
        7.5,
        0.24
      ],
      [
        3.2,
        0.36
      ]
    ],
    "shadowOffset": [
      1.8,
      2.6
    ],
    "innerShadowOffset": [
      0.8,
      0.8
    ],
    "rivetRadii": [
      2.1,
      1.15
    ]
  },
  "pulse": {
    "themes": {
      "neon": {
        "bgAlpha": 0,
        "borderAlpha": 0,
        "accent": "#e879f9",
        "bgColor": "12,16,24"
      },
      "ecg": {
        "bgAlpha": 72,
        "borderAlpha": 38,
        "accent": "#28ff7e",
        "bgColor": "8,18,16"
      },
      "cyber": {
        "bgAlpha": 84,
        "borderAlpha": 65,
        "accent": "#ff4655",
        "bgColor": "15,25,35"
      },
      "glass": {
        "bgAlpha": 64,
        "borderAlpha": 22,
        "accent": "#f472b6",
        "bgColor": "18,22,32"
      },
      "ring": {
        "bgAlpha": 68,
        "borderAlpha": 20,
        "accent": "#ff9500",
        "bgColor": "15,17,22"
      },
      "pixel": {
        "bgAlpha": 82,
        "borderAlpha": 85,
        "accent": "#ff4655",
        "bgColor": "24,28,34"
      }
    },
    "cloveOrbitTiltDeg": -18.0,
    "cloveOrbitRxRatio": 0.49,
    "cloveOrbitRyRatio": 0.17,
    "ecgAreaTopAlpha": 0.26,
    "bpmShadowOffset": [
      2.4,
      3.4
    ]
  },
  "gear": {
    "accentPairs": {
      "#38bdf8": "#c084fc",
      "#e879f9": "#ff4d6d",
      "#ff3b6b": "#ff8a00"
    },
    "bladeShadowOffset": [
      2.0,
      2.4
    ],
    "swapFlashMs": 320
  }
};
  root.SUITE_DESIGN = Object.freeze(SPEC);
})(typeof window !== 'undefined' ? window : globalThis);
