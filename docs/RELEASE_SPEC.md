# 自動リリースワークフロー仕様書 (`docs/RELEASE_SPEC.md`)

本ドキュメントは、AetherWin の iOS 未署名 IPA 自動リリース基盤（`.github/workflows/release-ios.yml`）の厳密な仕様を定義する。

## 1. トリガと権限

- **ワークフローファイル**: `.github/workflows/release-ios.yml`
- **トリガ (`on`)**:
  1. **SemVer タグプッシュ**: `push.tags: ['v*.*.*']`（例: `v0.1.0`, `v1.0.2`）。
  2. **手動トリガ (`workflow_dispatch`)**:
     - `inputs.version`（必須・文字列、例: `v0.1.0`）。先頭に `v` が無い場合はワークフロー内で正規化するか `v*.*.*` 形式を要求する。
- **権限 (`permissions`)**:
  - `contents: write`（`GITHUB_TOKEN` を使ってタグ／リリース作成およびアセットアップロードを行うため必須）。
- **ランナー (`runs-on`)**:
  - 必ず `macos-15` を明示指定する（`macos-latest` は使用禁止）。

## 2. ビルド手順と `build-ios.yml` との整合性維持ルール

`.github/workflows/release-ios.yml` の iOS ARM64 ビルド手順は、`.github/workflows/build-ios.yml` と**同一のツール・CMake フラグ・XcodeGen 設定**を維持しなければならない：

1. **ツール準備**: `brew install cmake ninja xcodegen`
2. **Unicorn Engine v2.1.1 ソース準備**:
   - `git clone --depth 1 --branch 2.1.1 https://github.com/unicorn-engine/unicorn.git third_party/unicorn`（失敗時は公式リリース tarball `2.1.1.tar.gz` へフォールバック）。
3. **iOS TXM Split-W^X JIT パッチ適用**:
   - `python3 scripts/patch_unicorn_ios_jit.py third_party/unicorn` を実行し、`uc_ios_set_jit_pool` および TCG Split-W^X パッチを適用する。
4. **Unicorn ARM64 静的ビルド**:
   - `-DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphoneos -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=17.0 -DUNICORN_ARCH=x86 -DUNICORN_BUILD_TESTS=OFF -DUNICORN_INSTALL=OFF -DBUILD_SHARED_LIBS=OFF -DCMAKE_BUILD_TYPE=Release -DCMAKE_POLICY_VERSION_MINIMUM=3.5`
   - `build_ios_unicorn/libunicorn.a` および `third_party/unicorn/include` を `ios/build_deps/` へ配置。
5. **`aetherwin_core` ARM64 静的ビルド**:
   - `cmake -S core -B build_ios_core -G Ninja` に同一の iOS ARM64 フラグと `AETHERWIN_UNICORN_INCLUDE_DIR` / `AETHERWIN_UNICORN_LIBRARY` を渡してビルドし、`libaetherwin_core.a` を `ios/build_deps/lib/` へ配置。
6. **XcodeGen & `xcodebuild`**:
   - `cd ios && xcodegen generate`
   - `xcodebuild -project AetherWin.xcodeproj -scheme AetherWin -sdk iphoneos -configuration Release -derivedDataPath build CODE_SIGNING_ALLOWED=NO CODE_SIGNING_REQUIRED=NO build`

## 3. 成果物命名・チェックサム仕様

- **バージョン変数 `VERSION`**:
  - `github.ref_type == 'tag'` の場合は `${{ github.ref_name }}`（例: `v0.1.0`）。
  - `workflow_dispatch` の場合は `${{ inputs.version }}`（`v` 接頭辞がない場合は補完）。
- **IPA ファイル名**:
  - `dist/AetherWin-${VERSION}-unsigned.ipa`（内部構造: `Payload/AetherWin.app`）。
- **SHA-256 チェックサムファイル**:
  - `dist/SHA256SUMS.txt`
  - `cd dist && shasum -a 256 "AetherWin-${VERSION}-unsigned.ipa" > SHA256SUMS.txt` で生成し、ファイル名のみ（ディレクトリパスなし）が記載されるようにする。

## 4. リリースノート自動生成 & GitHub Release 冪等公開

1. **リリースノート生成 (`release_notes.md`)**:
   - `CHANGELOG.md` から該当バージョン（`## [${VERSION}]` または `## ${VERSION}`）のセクションを抽出する（未記載時はフォールバックメッセージを出力）。
   - 前回タグ（`git describe --tags --abbrev=0 "${VERSION}^"` 等）から当該バージョンまでのコミット履歴（`git log --pretty=format:"- %s (%h)"`）を「コミット変更履歴」として追記する。
   - 生成した `.ipa` と `SHA256SUMS.txt` の利用・検証手順をフッターに添える。
2. **冪等な GitHub Release 作成・更新**:
   - 環境変数 `GH_TOKEN: ${{ secrets.GITHUB_TOKEN }}` を設定し、`gh release` CLI を使用する。
   - `gh release view "$VERSION"` が成功した場合（既存リリース再実行時）：
     - `gh release edit "$VERSION" --title "AetherWin $VERSION" --notes-file release_notes.md`
     - `gh release upload "$VERSION" "dist/AetherWin-${VERSION}-unsigned.ipa" "dist/SHA256SUMS.txt" --clobber`
   - 存在しない場合（新規リリース時）：
     - `gh release create "$VERSION" "dist/AetherWin-${VERSION}-unsigned.ipa" "dist/SHA256SUMS.txt" --title "AetherWin $VERSION" --notes-file release_notes.md`
3. **保険アーティファクト**:
   - `actions/upload-artifact@v4` でも `dist/AetherWin-${VERSION}-unsigned.ipa` および `dist/SHA256SUMS.txt` をアップロードする。
