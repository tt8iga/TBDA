# MCP仕様

TBDA.exe --mcp を起動し、UTF-8のJSON-RPCを標準入出力で1行ずつ送受信します。2026-07-28の server/discover・リクエスト単位のメタデータ、および2025-11-25／2025-06-18／2025-03-26／2024-11-05の initialize を利用できます。デスクトップUIを起動していない状態でも、ローカルエンジンにアクセスできます。同じ TBDA_HOME のUI、外部CLI、MCPは同じバージョン系列でセッションを共有します。settings_set の snapEnabled と snapGrid はUIの操作グリッドを保存します。MCPのtick引数は入力通りに処理されます。

tools/list の inputSchema、description、required で各ツールを確認できます。成功時にはJSONを content のテキストと対応版の structuredContent に返します。エラー時には isError と詳細を返します。audio_preview で path を省略すると、audio/wav のaudioコンテンツとしてIMA ADPCMを返します。2024-11-05の接続ではBase64をテキスト内のJSONで返します。

## ツール一覧

| 領域 | ツール |
|---|---|
| セッション | session_status、session_get、session_new、session_open、session_save、session_undo、session_redo、session_batch、session_history、session_audit_get、session_shutdown |
| 設定 | settings_get、settings_set |
| 編曲 | timeline_tempo、timeline_meter、track_add、track_remove、track_mix、track_audit、source_create、source_fork、clip_place、clip_edit、clip_duplicate、clip_remove、clip_split_bars、automation_set |
| MIDI | midi_import、midi_export、midi_original、clip_midi_get、clip_midi_edit、clip_transform |
| シンセ | synth_schema、synth_get、synth_set、sfx_place |
| VST3 | plugin_scan、plugin_probe、plugin_add、plugin_remove、plugin_move、plugin_bypass、plugin_parameters、plugin_set、plugin_preset_load、plugin_preset_save、plugin_performance、plugin_gui_open、plugin_gui_manual_open、plugin_gui_screenshot、plugin_gui_action、plugin_gui_file、plugin_gui_commit、plugin_gui_close、keyswitch_resolve、keyswitch_place |
| 試聴と出力 | transport_play、transport_stop、transport_seek、audio_render、audio_render_start、audio_render_status、audio_render_cancel、audio_analyze、audio_preview |

## 制作の流れ

1. session_status で設定と再生位置、session_get でトラックや素材のIDを取得します。
2. track_add で instrument または bus を作ります。音色は synth_set に渡したJSONを初期値で補完し、完全なパッチにします。synth_schema で合成方式、エンベロープ、LFO、マトリクスの指定を確認できます。
3. MIDIを取り込むには midi_import に外部ファイルの path または base64 を渡します。MIDIを使わない場合は source_create で notes と cc を直接定義します。sfx_place は音高・長さ・ベロシティを直接指定する効果音用の配置ツールです。
4. clip_place で素材をトラックと小節に割り当てます。同じ素材を使う各クリップには独立した位置、オフセット、長さ、トランスポーズ、ベロシティ倍率を指定できます。
5. audio_analyze と audio_preview で小節ごとの聴感・音響特徴を確認し、track_mix や automation_set でミックスを調整します。
6. session_save と audio_render でプロジェクトとWAVを保存し、必要に応じて stemsDir に各トラック・バスのWAVを出力します。

最小の素材の例

    {
      "name": "Pulse",
      "length": 3840,
      "notes": [
        {"tick": 0, "length": 900, "key": 60, "velocity": 93, "channel": 0},
        {"tick": 960, "length": 850, "key": 67, "velocity": 85, "channel": 0}
      ],
      "cc": [{"tick": 0, "cc": 1, "value": 40, "channel": 0}]
    }

時間の座標は、四分音符あたり960のtickと、1始まりのbarを使います。同じ位置引数に tick と bar を同時指定しないでください。小節の長さはその時点の拍子に従います。MIDIチャンネルは0–15、ノート番号とCCは0–127です。ミキサーはゲインが−100〜+12 dB、パンが−1〜+1、送信は sends の各要素に bus、gain、pre を渡します。ルーティングは有向非循環です。 track_mix の toggle は mute または solo を現在値から反転します。

source_fork は元の素材のIDを保ち、変更済み素材に新しいIDを割り当てます。既存クリップを変更済み素材に切り替えるときは clip_edit の values.source で参照を更新します。session_batch は operations に {name, arguments} の配列を受け取り、すべてが妥当なら1回のUndoステップとして適用します。track_add、source_create、clip_place に一意な id を明示すると、後続の同一バッチ内の操作からそのIDを参照できます。

automation_set の points は昇順の {tick, value} です。可変項目は gain、pan、cutoff、plugin:インスタンスID:パラメーターID です。VST3パラメーターは正規化値0–1を使います。plugin_parameters はID、表示名、既定値、現在値、表示用文字列を返します。

clip_midi_get は対象クリップの元素材のノート配列、CC、プロジェクトリビジョンを返します。clip_midi_edit の operation は add、update、remove で、update／remove の index はこの配列の0始まりの位置です。note の tick は素材内の位置です。並行編集がある場合は expectedSource と revision を併用してください。編集したクリップだけが独立した素材を参照します。

clip_transform は reverse_midi、reverse_audio、quantize、transpose を扱います。reverse_audio はクリップ区間の合成済み音声をインサート前で反転します。同一トラックの他クリップと重なっている場合は指定できません。

## トラックの発音と音域

MCPの起動時案内や resources/read の tbda://skills/track-audibility から、全トラックを検証する手順を取得できます。prompts/get では track-audibility を指定します。

    track_audit {}
    track_audit {"track":"TRACK_ID","probe":true,"maxProbes":12}
    track_audit {"track":"TRACK_ID","probeKeys":[28,35,40],"channel":0,"velocity":96,"minKey":36,"maxKey":84}

firstBar と bars は編曲上の集計範囲を指定します。probeKeys または probe を使う音響チェックには1つの音源トラックが必要です。結果は移調後の音高ごとの件数と、テストしたキーの response／no_response／inconclusive、ピーク、RMS、背景音です。プローブはドライ音源に指定MIDIを送るため、曲中のアーティキュレーションやエフェクト後の最終出力は keyswitch_resolve、audio_analyze、audio_preview で確認します。

## キースイッチ

MCP起動時の instructions が内蔵スキルを案内します。完全な手順は resources/read の tbda://skills/vst-keyswitch、または prompts/get の vst-keyswitch から読み込めます。

    keyswitch_resolve {"track":"TRACK_ID","instrument":"Exact library and patch","articulation":"Legato"}
    keyswitch_place {"track":"TRACK_ID","articulation":"Legato","tick":900,"length":45,"channel":0}

keyswitch_resolve は、指定したbus／channelに対するVST3 IKeyswitchControllerの一致を優先します。情報が取得できない場合はメーカー公式ドメインと確認できる場合に限り、既知のPDF、ドメイン指定検索、メーカー公式ページ上のPDFリンクを確認します。直接確認できた公式PDFを pdfUrl で指定できます。firstPage と pages でOCR範囲を変更し、refresh で再取得できます。

プラグインから数字を一意に確認できた場合、keyswitch_place が音楽トラックに短いトリガーを配置します。PDF由来の結果にはページ番号と抜粋が含まれ、配置操作を確定するには key でMIDIノート番号を指定します。キー名のオクターブ基準は製品間で異なります。検索サービス、PDF公開状況、認証、OCR言語やページ品質によっては候補が得られません。

## サンプルと特徴量

WAVは48 kHz／2チャンネル／PCM24です。audio_preview の圧縮形式は同じサンプルレートのステレオIMA ADPCM WAVで、インラインは35秒までです。audio_analyze の featureFrames は出力時間を等分してまとめる数で、1–128を指定します。短い音声では解析可能フレーム数に制限されます。クロマ順は C, C#, D, D#, E, F, F#, G, G#, A, A#, B です。ピークはサンプルピーク、統合LUFSは48 kHzのK-weightingと絶対／相対ゲートを用い、400 msの分析区間に満たない場合やゲートを通過する区間がない場合はnullです。

- [Model Context Protocol 2026-07-28](https://modelcontextprotocol.io/specification/2026-07-28)
- [Model Context Protocol 2025-11-25](https://modelcontextprotocol.io/specification/2025-11-25)
- [Steinberg IKeyswitchController](https://steinbergmedia.github.io/vst3_doc/vstinterfaces/classSteinberg_1_1Vst_1_1IKeyswitchController.html)



## 専用VST3エディター

標準APIで操作できるパラメーターとプリセットは plugin_parameters、plugin_set、plugin_preset_load を使います。

1. plugin_gui_open にインスタンスIDを渡します。
2. plugin_gui_screenshot から image/png と structuredContent の幅、高さ、imageId を取得します。
3. plugin_gui_action に imageId と action を渡します。click、double_click、move、scrollは画像内の x、yを、dragは追加で toX、toYを指定します。textには text、keyには key を渡します。ダイアログの出現やサイズ変更後は画像を取得し直します。
4. 標準Windowsファイル選択が開いたら、plugin_gui_file に既存ファイルの絶対パスを渡します。
5. plugin_gui_commit で変更を保存し、plugin_gui_close で閉じます。

plugin_gui_manual_open は人間用の通常ウィンドウを開きます。人間が編集を終えたら plugin_gui_commit で反映します。plugin_move の position はトラックまたはマスターのエフェクトラック内で0始まりです。

plugin_performance は直近のDSP処理時間、全体時間、実時間換算比率、ワーカーのメモリ情報を返します。

## バックグラウンド書き出しと履歴

transport_play は音源の初期化を待たずに返ります。再生信号は realtime-blocks です。session_status の transport.playing が再生要求中、buffering が出力の準備待ち、previewPending が音源準備中を表します。renderedBlocks、underruns、latencySamples でリアルタイム処理を確認できます。transport_seek は再生中も停止中も使えます。track_mix の mute／solo 操作後も再生が継続します。

audio_render は完了まで待ちます。audio_render_start は job を返し、audio_render_status で queued、rendering、writing、complete、failed、cancelled を取得できます。audio_render_cancel はキャンセルを要求します。VST3の処理中は当該プラグインの戻りを待ちます。範囲とプロジェクトのリビジョンは開始時に固定します。

既定で protectHeadroom が有効です。結果には appliedGainDb、cacheHits、tracksRendered が入ります。allowPluginFallback を有効にすると、異常なエフェクトのバイパスや異常な楽器の無音化を許可します。softenEnd は終端を4 msでフェードします。小節範囲を明示した書き出しでは既定で無効です。

session_history の entry を session_audit_get に渡すと、MCP／CLIの要求と応答を確認できます。サイズが大きいデータはバイト数表示に置き換えられます。

内蔵スキルの入口は tbda://skills/audio-production です。音源に必要な処理だけを行い、VST3標準APIと公式マニュアルを優先します。
