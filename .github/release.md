TrackExit は **VB-CABLE Bridge** に名称を変更しました。Windows x64 用 VST3 です。

## 音量とメーター

CABLE（送信）と DAW（ホストに戻す音量）の初期値はどちらも 0 dB です。各フェーダー下の数値欄をクリックすると dB 値を直接入力できます。最下部でミュート、最大 +6 dB です。Sync to CABLE がオンの間は CABLE 側で両方を調整します。IN は入力、各 OUT は隣のフェーダーを通した信号を左右別に表示します。

旧版の音量と同期設定は初期値に戻ります。

## 1. VB-CABLE を導入する（初回のみ）

すでに通常版の VB-CABLE を導入済みの場合は、手順 2 に進んでください。

1. [VB-Audio 公式サイト](https://vb-audio.com/Cable/) の「VB-CABLE Virtual Audio Device」から Windows 版の ZIP をダウンロードします。
2. ZIP を右クリックして「すべて展開」を選びます。
3. 展開したフォルダー内の `VBCABLE_Setup_x64.exe` を右クリックし、「管理者として実行」を選びます。
4. 「Install Driver」をクリックし、インストールが完了したら PC を再起動します。
5. Windows の「設定」→「システム」→「サウンド」で、出力デバイスの一覧に「CABLE Input (VB-Audio Virtual Cable)」があることを確認します。既定の出力先を変更する必要はありません。

## 2. VB-CABLE Bridge を導入する

1. DAW を終了し、このページの Assets から **VB-CABLE-Bridge.vst3** をダウンロードします。
2. 旧版の `TrackExit.vst3` や ZIP 版の `VB-CABLE Bridge.vst3` フォルダーがある場合は、重複を避けるため VST3 フォルダーの外へ移動します。
3. ダウンロードした `VB-CABLE-Bridge.vst3` ファイルをそのまま `C:\Program Files\Common Files\VST3\` にコピーします。
4. DAW を起動し、マスター出力など配信したいチャンネルのインサートに VB-CABLE Bridge を挿します。CABLE Input に自動接続します。

OBS で受け取る場合は「音声入力キャプチャ」で **CABLE Output (VB-Audio Virtual Cable)** を選びます。DAW 側で音を聴いている場合は、二重再生を防ぐため OBS の音声モニタリングをオフにします。
