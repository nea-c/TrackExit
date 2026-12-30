using System;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Reflection;
using System.Windows.Forms;

class Setup : Form {
  const string site = "https://vb-audio.com/Cable/";
  static readonly string root = Path.Combine(
    Environment.GetFolderPath(Environment.SpecialFolder.CommonProgramFiles), "VST3");

  Setup() {
    Text = "TrackExit Setup";
    Font = new Font("Yu Gothic UI", 10);
    AutoScaleMode = AutoScaleMode.Dpi;
    ClientSize = new Size(520, 252);
    StartPosition = FormStartPosition.CenterScreen;
    FormBorderStyle = FormBorderStyle.FixedDialog;
    MaximizeBox = false;
    var title = new Label {
      Text = "TrackExit   /   Windows x64", Bounds = new Rectangle(22, 18, 480, 34),
      Font = new Font("Segoe UI", 15, FontStyle.Bold)
    };
    var instructions = new Label {
      Text = "Cubase を終了してから TrackExit をインストールしてください。\n\n配信には VB-CABLE が必要です。未導入の場合は公式サイトから別途インストールし、PC を再起動してください。",
      Bounds = new Rectangle(24, 64, 470, 88)
    };
    var link = new LinkLabel {
      Text = "VB-CABLE 公式サイトを開く", Bounds = new Rectangle(24, 154, 420, 28)
    };
    link.LinkClicked += (sender, args) => Process.Start(new ProcessStartInfo(site) {
      UseShellExecute = true
    });
    var install = new Button {
      Text = "TrackExit をインストール", Bounds = new Rectangle(188, 198, 204, 36)
    };
    install.Click += (sender, args) => {
      try {
        if (!Install(root)) return;
        MessageBox.Show("インストール完了。Cubase で TrackExit を挿すと、VB-CABLE に自動接続します。", Text);
        Close();
      } catch (Exception error) {
        MessageBox.Show(error.Message, Text, MessageBoxButtons.OK, MessageBoxIcon.Error);
      }
    };
    var cancel = new Button {
      Text = "閉じる", Bounds = new Rectangle(402, 198, 94, 36), DialogResult = DialogResult.Cancel
    };
    CancelButton = cancel;
    Controls.AddRange(new Control[] { title, instructions, link, install, cancel });
  }

  static void Extract(string resource, string path) {
    Directory.CreateDirectory(Path.GetDirectoryName(path));
    using (var input = Assembly.GetExecutingAssembly().GetManifestResourceStream(resource))
    using (var output = File.Open(path, FileMode.CreateNew))
      input.CopyTo(output);
  }

  static bool Install(string root) {
    string target = Path.Combine(root, "TrackExit.vst3");
    string stage = Path.Combine(root, "TrackExit-" + Guid.NewGuid().ToString("N"));
    string backup = stage + ".previous";
    if (File.Exists(target))
      throw new IOException("TrackExit.vst3 が単一ファイルとして存在します。移動してから再試行してください。");
    bool update = Directory.Exists(target);
    if (update && MessageBox.Show("既存の TrackExit を更新しますか？", "TrackExit",
        MessageBoxButtons.YesNo) != DialogResult.Yes) return false;
    try {
      Extract("plugin", Path.Combine(stage, @"Contents\x86_64-win\TrackExit.vst3"));
      Extract("metadata", Path.Combine(stage, @"Contents\Resources\moduleinfo.json"));
      if (update) Directory.Move(target, backup);
      try {
        Directory.Move(stage, target);
      } catch {
        if (update) Directory.Move(backup, target);
        throw;
      }
    } finally {
      if (Directory.Exists(stage)) Directory.Delete(stage, true);
    }
    if (update) {
      foreach (var file in new[] { @"Contents\x86_64-win\TrackExit.vst3", @"Contents\Resources\moduleinfo.json" })
        File.Delete(Path.Combine(backup, file));
      foreach (var dir in new[] { @"Contents\x86_64-win", @"Contents\Resources", "Contents", "" }) {
        var path = Path.Combine(backup, dir);
        if (Directory.Exists(path) && Directory.GetFileSystemEntries(path).Length == 0)
          Directory.Delete(path);
      }
    }
    return true;
  }

  [STAThread]
  static void Main() {
    Application.EnableVisualStyles();
    Application.Run(new Setup());
  }
}


