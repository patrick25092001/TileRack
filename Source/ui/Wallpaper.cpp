// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "Wallpaper.h"
#include "../cfg/Paths.h"

namespace tr::ui
{

void Wallpaper::setSource (const Theme& theme, const juce::String& imagePath)
{
    const auto colourChanged = theme.background != background || theme.accent != accent || theme.accent2 != accent2;
    background = theme.background;
    accent = theme.accent;
    accent2 = theme.accent2;

    const auto file = imagePath.trim().isEmpty() ? juce::File() : resolvePath (imagePath);
    const auto time = file != juce::File() && file.existsAsFile() ? file.getLastModificationTime() : juce::Time();
    auto imageChanged = file != imageFile || time != imageTime;

    if (imageChanged)
    {
        imageFile = file;
        imageTime = time;
        source = {};
        imageError = false;

        if (file != juce::File())
        {
            if (file.existsAsFile())
                source = juce::ImageFileFormat::loadFrom (file);

            imageError = ! source.isValid();
        }
    }

    if (colourChanged || imageChanged)
        invalidate();
}

void Wallpaper::draw (juce::Graphics& g, juce::Rectangle<int> area, float scale)
{
    if (area.isEmpty())
        return;

    scale = juce::jlimit (0.25f, 8.0f, scale);
    const juce::Point<int> pixelSize (juce::jmax (1, juce::roundToInt ((float) area.getWidth() * scale)),
                                      juce::jmax (1, juce::roundToInt ((float) area.getHeight() * scale)));

    if (! cached.isValid() || cachedSize != pixelSize)
    {
        cached = source.isValid() ? renderCover (source, pixelSize, background)
                                  : renderProcedural (pixelSize, background, accent, accent2);
        cachedSize = pixelSize;
    }

    g.drawImage (cached, area.toFloat());
}

//==============================================================================
juce::Image Wallpaper::renderProcedural (juce::Point<int> pixelSize, juce::Colour bg, juce::Colour a1,
                                         juce::Colour a2)
{
    const auto w = juce::jmax (1, pixelSize.x), h = juce::jmax (1, pixelSize.y);
    juce::Image image (juce::Image::RGB, w, h, false, juce::SoftwareImageType());

    {
        juce::Graphics g (image);
        g.fillAll (bg.withAlpha (1.0f));

        const auto fw = (float) w, fh = (float) h;
        const auto d = juce::jmax (fw, fh);
        const auto bounds = juce::Rectangle<float> (fw, fh);

        auto glow = [&] (juce::Point<float> centre, float radius, juce::Colour colour, float alpha)
        {
            colour = colour.withAlpha (1.0f);
            juce::ColourGradient gradient (colour.withAlpha (alpha), centre,
                                           colour.withAlpha (0.0f), centre.translated (radius, 0.0f), true);
            gradient.addColour (0.25, colour.withAlpha (alpha * 0.72f));
            gradient.addColour (0.5, colour.withAlpha (alpha * 0.32f));
            gradient.addColour (0.75, colour.withAlpha (alpha * 0.09f));
            g.setGradientFill (gradient);
            g.fillRect (bounds);
        };

        glow ({ fw * 0.14f, fh * 0.16f }, d * 0.62f, a1, 0.16f);
        glow ({ fw * 0.90f, fh * 0.94f }, d * 0.58f, a2, 0.12f);
        glow ({ fw * 0.58f, fh * 0.38f }, d * 0.34f, a1.interpolatedWith (a2, 0.5f), 0.045f);

        // Faint vignette towards the corners.
        const auto centre = bounds.getCentre();
        juce::ColourGradient vignette (juce::Colours::black.withAlpha (0.0f), centre,
                                       juce::Colours::black.withAlpha (0.42f),
                                       centre.translated (std::hypot (fw, fh) * 0.5f, 0.0f), true);
        vignette.addColour (0.55, juce::Colours::black.withAlpha (0.0f));
        vignette.addColour (0.8, juce::Colours::black.withAlpha (0.14f));
        g.setGradientFill (vignette);
        g.fillRect (bounds);
    }

    // Ordered +-1 LSB noise: 8-bit gradients on a dark background band visibly otherwise.
    {
        juce::Image::BitmapData data (image, juce::Image::BitmapData::readWrite);

        for (int y = 0; y < h; ++y)
        {
            auto* row = data.getLinePointer (y);

            for (int x = 0; x < w; ++x)
            {
                auto hash = (std::uint32_t) x * 374761393u + (std::uint32_t) y * 668265263u;
                hash = (hash ^ (hash >> 13)) * 1274126177u;
                const auto noise = (int) ((hash >> 16) % 3u) - 1;

                if (noise == 0)
                    continue;

                auto* p = row + x * data.pixelStride;

                for (int c = 0; c < 3; ++c)
                    p[c] = (juce::uint8) juce::jlimit (0, 255, (int) p[c] + noise);
            }
        }
    }

    return image;
}

juce::Image Wallpaper::renderCover (const juce::Image& src, juce::Point<int> pixelSize, juce::Colour bg)
{
    const auto w = juce::jmax (1, pixelSize.x), h = juce::jmax (1, pixelSize.y);
    juce::Image image (juce::Image::RGB, w, h, false, juce::SoftwareImageType());
    juce::Graphics g (image);
    g.fillAll (bg.withAlpha (1.0f));

    if (src.isValid())
    {
        g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
        g.drawImage (src, juce::Rectangle<float> ((float) w, (float) h), juce::RectanglePlacement::fillDestination);
    }

    return image;
}

juce::File Wallpaper::resolvePath (const juce::String& pathIn)
{
    auto path = pathIn.trim().unquoted().trim();

    if (path.isEmpty())
        return {};

    if (path == "~" || path.startsWith ("~/") || path.startsWith ("~\\"))
        return juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile (path.substring (2));

    if (juce::File::isAbsolutePath (path))
        return juce::File (path);

    return cfg::getDataDirectory().getChildFile (path);
}

} // namespace tr::ui
