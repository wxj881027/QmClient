import { BusinessError } from '@kit.BasicServicesKit';
import { abilityAccessCtrl, UIAbility, Want } from '@kit.AbilityKit';
import { window } from '@kit.ArkUI';
import { i18n } from '@kit.LocalizationKit';
import { inputMethod } from '@kit.IMEKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import pointer from '@ohos.multimodalInput.pointer';
import session from 'libmain.so';
import sdl from 'libSDL3.so';
import { ensureEngineAssets } from './EngineAssets';

export default class EntryAbility extends UIAbility {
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

  onWindowStageCreate(windowStage: window.WindowStage): void {
    // Stage 模型不会自动加载 main_pages：必须在 WindowStage 创建后显式载入
    // Index，XComponent 才会建立 SDL 所需的原生 surface。
    windowStage.loadContent('pages/Index', (error: BusinessError) => {
      if (error.code) {
        hilog.error(0, 'QmClient', 'Could not load QmClient page: %{public}d %{public}s', error.code, error.message);
        void this.context.terminateSelf();
      }
    });
  }
}
