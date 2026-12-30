TrackExit は **VB-CABLE Bridge** に名称を変更しました。Windows x64 用 VST3 です。

## r4.0 の音量設定

- **CABLE** で VB-CABLE の「CABLE Input」に送る音量を調整します。左右のメーターは送信音量を反映します。
- **Sync to CABLE** は初期設定でオンです。Cubase に戻る音量が CABLE に連動します。旧版のプロジェクトも保存済みの音量で同期して開きます。
- チェックを外すと **Cubase** で手元の音量を独立して調整できます。再び同期したあとにチェックを外すと、前の個別設定に戻ります。両方の音量と同期状態はプロジェクトに保存されます。

## 1. VB-CABLE を導入する（初回のみ）

すでに通常版の VB-CABLE を導入済みの場合は、手順 2 に進んでください。

1. [VB-Audio 公式サイト](https://vb-audio.com/Cable/) の「VB-CABLE Virtual Audio Device」から Windows 版の ZIP をダウンロードします。
2. ZIP を右クリックして「すべて展開」を選びます。
3. 展開したフォルダー内の `VBCABLE_Setup_x64.exe` を右クリックし、「管理者として実行」を選びます。
4. 「Install Driver」をクリックし、インストールが完了したら PC を再起動します。
5. Windows の「設定」→「システム」→「サウンド」で、出力デバイスの一覧に「CABLE Input (VB-Audio Virtual Cable)」があることを確認します。既定の出力先を変更する必要はありません。

## 2. VB-CABLE Bridge を導入する

1. Cubase を終了し、このページの Assets から **VB-CABLE-Bridge.vst3** をダウンロードします。
2. 旧版の `TrackExit.vst3` や ZIP 版の `VB-CABLE Bridge.vst3` フォルダーがある場合は、重複を避けるため VST3 フォルダーの外へ移動します。
3. ダウンロードした `VB-CABLE-Bridge.vst3` ファイルをそのまま `C:\Program Files\Common Files\VST3\` にコピーします。
4. Cubase を起動し、Stereo Out など配信したいチャンネルのインサートに VB-CABLE Bridge を挿します。CABLE Input に自動接続します。

OBS で受け取る場合は「音声入力キャプチャ」で **CABLE Output (VB-Audio Virtual Cable)** を選びます。Cubase 側で音を聴いている場合は、二重再生を防ぐため OBS の音声モニタリングをオフにします。
