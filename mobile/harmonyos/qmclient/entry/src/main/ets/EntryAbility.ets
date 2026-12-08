import { abilityAccessCtrl, UIAbility, Want } from '@kit.AbilityKit';
import { i18n } from '@kit.LocalizationKit';
import { inputMethod } from '@kit.IMEKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import pointer from '@ohos.multimodalInput.pointer';
import session from 'libmain.so';
import sdl from 'libSDL3.so';
import { ensureEngineAssets } from './EngineAssets';

export default class EntryAbility extends UIAbility {
  // 鸿蒙把返回手势/ESC 交给 Ability 处理；转成游戏内 ESC，避免直接退到桌面。
  onBackPressed(): boolean {
    hilog.info(0, 'QmClient', 'onBackPressed');
    session.sendEscapeKey();
    return true;
  }

  onCreate(_want: Want): void {
    try {
      const directory = ensureEngineAssets(this.context);
      session.prepareEngine(directory);
      sdl.provideArkTSObjects(
        this,
        abilityAccessCtrl.createAtManager(),
        i18n.System,
        pointer.setPointerVisibleSync,
        inputMethod.getController()
      );
    } catch (error) {
      hilog.error(0, 'QmClient', 'Could not start QmClient: %{public}s', String(error));
      void this.context.terminateSelf();
    }
  }
}
