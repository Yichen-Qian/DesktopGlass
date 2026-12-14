#include <windows.h>
#undef GetCurrentTime
#include "SearchGlass.h"
#include <winrt/Windows.Foundation.Collections.h>
#include <string>
#include <utility>

namespace search_glass {

namespace {

// The Windows Search home page is a local package document. Its groups and commands remain native to Search.
constexpr wchar_t stylePage[] = LR"JS((function (dark, red, green, blue, density) {
    var key = '__desktopGlassSearch';
    var old = window[key];
    if (old) {
        var css = theme();
        if (old.palette.textContent !== css) old.palette.textContent = css;
        return 'ready';
    }
    function theme() {
        var ink = dark ? '#fafbfd' : '#121822';
        var color = red + ',' + green + ',' + blue;
        var panel = 'rgba(' + color + ',' + density + ')';
        return '#root,#root .groupTitle,#root .groupHeader,#root .suggestion,#root .suggestion .suggDetailsContainer,' +
            '#root .suggestion .suggText,#root .suggestion .suggTitle,#optionsButton,' +
            '#localPane .previewDataSection,#localPane .details,#localPane button{color:' + ink + '!important}' +
            '#qfContainer ul.suggsList,#qfContainer li.suggestion.selectable,#qfContainer #optionsButton,#localPane.previewContainer{' +
            'background:' + panel + '!important;border-color:rgba(164,191,217,.20)!important;' +
            'box-shadow:none!important}' +
            // Search Home reserves a transparent border for input feedback. Keep its layout and hit area.
            '#root.zeroInput19H1 #qfContainer ul.suggsList,' +
            '#root.zeroInput19H1 #qfContainer li.suggestion.selectable:not(:focus):not(.sa_hv):not([aria-selected=true]),' +
            '#root.zeroInput19H1 #qfContainer li.suggestion.selectable:hover{' +
            'background:transparent!important;border-color:transparent!important}' +
            '#root.zeroInput19H1 #qfContainer li.suggestion.selectable:hover:focus-visible{' +
            'outline-color:transparent!important}' +
            '#qfContainer li.suggestion.selectable .suggDetailsContainer,#qfContainer li.suggestion.selectable .suggContainer{' +
            'background:transparent!important;box-shadow:none!important}' +
            '#root .scope-tile:not([aria-selected=true]) .scope-tile__title{' +
            'background:' + panel + '!important;color:' + ink + '!important}' +
            '#qfContainer li.suggestion.selectable:focus-visible,#qfContainer #optionsButton:focus-visible{' +
            'outline:1px solid rgba(141,183,234,.84)!important;outline-offset:-2px}';
    }
    if (!document.head || !document.body) return 'pending';
    var palette = document.createElement('style');
    palette.textContent = theme();
    document.head.appendChild(palette);
    var canvas = document.createElement('canvas');
    canvas.setAttribute('aria-hidden','true');
    canvas.style.cssText = 'position:fixed;left:0;top:0;width:100%;height:100%;pointer-events:none;z-index:1000000';
    document.body.appendChild(canvas);
    var pointer = null, queued = false;
    function queue() { if (!queued) { queued = true; requestAnimationFrame(draw); } }
    function move(e) { pointer = [e.clientX,e.clientY]; queue(); }
    function exit() { pointer = null; queue(); }
    function draw() {
        queued = false;
        var scale = Math.min(2,window.devicePixelRatio || 1);
        var width = Math.round(innerWidth * scale), height = Math.round(innerHeight * scale);
        if (canvas.width !== width || canvas.height !== height) { canvas.width = width; canvas.height = height; }
        var g = canvas.getContext('2d');
        g.setTransform(scale,0,0,scale,0,0);
        g.clearRect(0,0,innerWidth,innerHeight);
        if (!pointer) return;
        var px = pointer[0], py = pointer[1];
        var targets = '#qfContainer li.suggestion.selectable,#qfContainer #optionsButton';
        var items;
        if (document.querySelector('#root.zeroInput19H1')) {
            // On Home, illuminate only the hit item, including when its icon or label is under the pointer.
            var hit = document.elementFromPoint(px,py);
            var itemAtPointer = hit && hit.closest(targets);
            if (!itemAtPointer) return;
            items = [itemAtPointer];
        } else items = document.querySelectorAll(targets);
        for (var i=0;i<items.length;i++) {
            var item=items[i], box=item.getBoundingClientRect();
            var x=box.left+1, y=box.top+1, w=box.width-2, h=box.height-2;
            if (w<8 || h<8 || y+h<0 || y>innerHeight || x+w<0 || x>innerWidth) continue;
            var dx=Math.max(x-px,px-x-w,0), dy=Math.max(y-py,py-y-h,0);
            var reach=1-Math.sqrt(dx*dx+dy*dy)/36;
            if (reach<=0) continue;
            var nativeRadius=parseFloat(getComputedStyle(item).borderTopLeftRadius);
            var r=Math.min(nativeRadius||6,w/2,h/2);
            g.beginPath(); g.moveTo(x+r,y); g.lineTo(x+w-r,y); g.quadraticCurveTo(x+w,y,x+w,y+r);
            g.lineTo(x+w,y+h-r); g.quadraticCurveTo(x+w,y+h,x+w-r,y+h);
            g.lineTo(x+r,y+h); g.quadraticCurveTo(x,y+h,x,y+h-r);
            g.lineTo(x,y+r); g.quadraticCurveTo(x,y,x+r,y); g.closePath();
            if (dx===0 && dy===0) { g.lineWidth=1; g.strokeStyle='rgba(218,237,253,.60)'; g.stroke(); }
            var light=g.createRadialGradient(px,py,0,px,py,30+42*reach);
            light.addColorStop(0,'rgba(255,252,242,'+(.92*reach)+')');
            light.addColorStop(.53,'rgba(188,225,253,'+(.5*reach)+')'); light.addColorStop(1,'rgba(188,225,253,0)');
            g.lineWidth=1.5; g.strokeStyle=light; g.stroke();
        }
    }
    document.addEventListener('pointermove',move,true);
    document.addEventListener('mousemove',move,true);
    document.documentElement.addEventListener('pointerleave',exit);
    window.addEventListener('blur',exit);
    document.addEventListener('scroll',queue,true);
    window[key] = {palette:palette, point:function (x,y) {
        var outside=x<0 || y<0 || x>=innerWidth || y>=innerHeight;
        if (outside && !pointer) return;
        pointer=outside ? null : [x,y]; queue();
    }, dispose:function () {
        document.removeEventListener('pointermove',move,true);
        document.removeEventListener('mousemove',move,true);
        document.documentElement.removeEventListener('pointerleave',exit);
        window.removeEventListener('blur',exit);
        document.removeEventListener('scroll',queue,true);
        canvas.remove(); palette.remove(); delete window[key];
    }};
    return 'ready';
})JS";

}

void Surface::Apply(bool enabled, bool lightText, int blur, int tint, int pointerX, int pointerY, bool newDocument)
{
    if (newDocument)
    {
        // A completion from the previous document says nothing about this one.
        update = nullptr;
        wasEnabled = false;
        nextRefresh = 0;
    }
    if (!enabled && !wasEnabled && !update) return;
    auto web = view.get();
    if (!web) return;
    if (!newDocument && enabled && (!web.IsLoaded() || !web.XamlRoot() || !web.XamlRoot().IsHostVisible())) return;
    if (update)
    {
        using winrt::Windows::Foundation::AsyncStatus;
        if (update.Status() == AsyncStatus::Started) return;
        auto finished = std::exchange(update, nullptr);
        bool ready = false;
        try { ready = finished.Status() == AsyncStatus::Completed && finished.GetResults() == L"ready"; }
        catch (winrt::hresult_error const&) {}
        if (!ready)
        {
            nextRefresh = 0;
            wasEnabled = true; // A failed removal must also be retried.
        }
    }
    const auto uri = web.Source();
    if (!uri || uri.SchemeName() != L"ms-appx-web" || uri.Host() != L"microsoftwindows.client.cbs") return;
    const auto now = GetTickCount64();
    const auto refresh = !wasEnabled || lightText != lastLightText || blur != lastBlur || tint != lastTint || now >= nextRefresh;
    const auto motion = pointerX != lastPointerX || pointerY != lastPointerY;
    if ((enabled && !refresh && !motion) || (!enabled && !wasEnabled)) return;

    std::wstring script;
    if (enabled)
    {
        const auto color = tint ? static_cast<unsigned int>(tint) : lightText ? 0x16283Eu : 0x384955u;
        const auto opacity = (tint ? .15 : .075) + blur * .004;
        if (refresh)
        {
            script = stylePage;
            script += L"(" + std::to_wstring(lightText) + L"," + std::to_wstring((color >> 16) & 255) + L"," +
                std::to_wstring((color >> 8) & 255) + L"," + std::to_wstring(color & 255) + L"," +
                std::to_wstring(opacity) + L"));";
        }
        script += L"window.__desktopGlassSearch && window.__desktopGlassSearch.point(" + std::to_wstring(pointerX) + L"," +
            std::to_wstring(pointerY) + L");window.__desktopGlassSearch ? 'ready' : 'pending'";
    }
    else script = L"(window.__desktopGlassSearch && window.__desktopGlassSearch.dispose()) || 'ready'";
    auto arguments = winrt::single_threaded_vector<winrt::hstring>();
    arguments.Append(winrt::hstring(script));
    update = web.InvokeScriptAsync(L"eval", arguments);
    if (enabled && refresh) nextRefresh = now + 900;
    wasEnabled = enabled;
    lastLightText = lightText;
    lastBlur = blur;
    lastTint = tint;
    lastPointerX = pointerX;
    lastPointerY = pointerY;
}

}
