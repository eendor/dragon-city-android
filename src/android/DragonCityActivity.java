package org.preservation.dragoncity.offline;

import android.content.res.AssetManager;
import android.graphics.Color;
import android.os.Bundle;
import android.view.View;
import android.widget.RelativeLayout;
import org.libsdl.app.SDLActivity;

/** Full-screen landscape offline Dragon City host activity. */
public class DragonCityActivity extends SDLActivity {
    private static native void nativeSetAssetManager(AssetManager assetManager);

    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL3", "wgpu_native", "dragoncity" };
    }

    @Override
    protected String getMainFunction() {
        return "SDL_main";
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        if (!mBrokenLibraries) {
            nativeSetAssetManager(getAssets());
        }
        if (mLayout instanceof RelativeLayout && mSurface != null) {
            RelativeLayout.LayoutParams stage = new RelativeLayout.LayoutParams(
                RelativeLayout.LayoutParams.MATCH_PARENT,
                RelativeLayout.LayoutParams.MATCH_PARENT);
            stage.addRule(RelativeLayout.CENTER_IN_PARENT);
            mSurface.setLayoutParams(stage);
            mLayout.setBackgroundColor(Color.BLACK);
        }
        getWindow().getDecorView().setSystemUiVisibility(
            View.SYSTEM_UI_FLAG_LAYOUT_STABLE |
            View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN |
            View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION |
            View.SYSTEM_UI_FLAG_FULLSCREEN |
            View.SYSTEM_UI_FLAG_HIDE_NAVIGATION |
            View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
    }
}
