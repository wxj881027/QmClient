import { bundleManager, common } from '@kit.AbilityKit';
import { preferences } from '@kit.ArkData';
import { fileIo } from '@kit.CoreFileKit';
import { resourceManager } from '@kit.LocalizationKit';
import { hilog } from '@kit.PerformanceAnalysisKit';

const ASSET_SCHEMA = '3';
const PREFERENCES_NAME = 'qmclient_engine_assets';
const INSTALLED_VERSION = 'installedVersion';
const LOG_TAG = 'QmClientAssets';

class InstallCounts {
  files: number = 0;
  directories: number = 0;
}

function isFile(path: string): boolean {
  try {
    return fileIo.accessSync(path) && fileIo.statSync(path).isFile();
  } catch {
    return false;
  }
}

function isDirectory(path: string): boolean {
  try {
    return fileIo.accessSync(path) && fileIo.statSync(path).isDirectory();
  } catch {
    return false;
  }
}

function installDirectory(resources: resourceManager.ResourceManager, source: string, destination: string,
  counts: InstallCounts): void {
  if (!isDirectory(destination)) {
    fileIo.mkdirSync(destination, true);
  }
  counts.directories++;
  for (const name of resources.getRawFileListSync(source)) {
    const sourcePath = `${source}/${name}`;
    const destinationPath = `${destination}/${name}`;
    if (resources.isRawDir(sourcePath)) {
      installDirectory(resources, sourcePath, destinationPath, counts);
      continue;
    }

    const content = resources.getRawFileContentSync(sourcePath);
    const file = fileIo.openSync(destinationPath, fileIo.OpenMode.CREATE | fileIo.OpenMode.WRITE_ONLY |
      fileIo.OpenMode.TRUNC);
    try {
      fileIo.writeSync(file.fd, content.buffer, { length: content.byteLength });
      counts.files++;
    } finally {
      fileIo.closeSync(file);
    }
  }
}

function logSentinels(directory: string): boolean {
  const gamePng = `${directory}/data/game.png`;
  const mapres = `${directory}/data/mapres`;
  const defaultSkin = `${directory}/data/skins/default.png`;
  const skins7 = `${directory}/data/skins7`;
  const caBundle = `${directory}/data/cacert.pem`;
  const gamePngReady = isFile(gamePng);
  const mapresReady = isDirectory(mapres);
  const defaultSkinReady = isFile(defaultSkin);
  const skins7Ready = isDirectory(skins7);
  const caBundleReady = isFile(caBundle);
  hilog.info(0, LOG_TAG,
    'Asset check %{public}s: game.png=%{public}s mapres=%{public}s skins/default.png=%{public}s skins7=%{public}s cacert.pem=%{public}s',
    directory, gamePngReady ? 'present' : 'missing', mapresReady ? 'present' : 'missing',
    defaultSkinReady ? 'present' : 'missing', skins7Ready ? 'present' : 'missing',
    caBundleReady ? 'present' : 'missing');
  return gamePngReady && mapresReady && defaultSkinReady && skins7Ready && caBundleReady;
}

export function ensureEngineAssets(context: common.UIAbilityContext): string {
  const directory = `${context.filesDir}/engine`;
  const store = preferences.getPreferencesSync(context, { name: PREFERENCES_NAME });
  const versionCode = bundleManager.getBundleInfoForSelfSync(
    bundleManager.BundleFlag.GET_BUNDLE_INFO_DEFAULT).versionCode;
  const expectedVersion = `${versionCode}:${ASSET_SCHEMA}`;
  const installedVersion = store.getSync(INSTALLED_VERSION, '') as string;

  if (installedVersion === expectedVersion && logSentinels(directory)) {
    hilog.info(0, LOG_TAG, 'Engine assets up to date: %{public}s', expectedVersion);
    return directory;
  }

  hilog.info(0, LOG_TAG, 'Installing engine assets: rawfile engine/ -> %{public}s (%{public}s -> %{public}s)',
    directory, installedVersion.length > 0 ? installedVersion : 'none', expectedVersion);
  const counts = new InstallCounts();
  installDirectory(context.resourceManager, 'engine', directory, counts);
  hilog.info(0, LOG_TAG, 'Copied %{public}d files in %{public}d directories', counts.files, counts.directories);

  if (!logSentinels(directory)) {
    hilog.error(0, LOG_TAG, 'Engine assets incomplete after install; marker not updated');
    throw new Error('Engine assets are incomplete');
  }

  store.putSync(INSTALLED_VERSION, expectedVersion);
  store.flushSync();
  hilog.info(0, LOG_TAG, 'Engine assets installed at %{public}s: %{public}s', directory, expectedVersion);
  return directory;
}
