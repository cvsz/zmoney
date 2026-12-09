#!/usr/bin/env python3
"""Generate a Thai storyboard draft that requires factual and compliance review."""

import argparse
import json
from pathlib import Path


def build_storyboard(product_name: str, audience: str, affiliate_link: str = "[AFFILIATE_LINK]") -> dict:
    return {
        "schema_version": "1.0.0-th",
        "product_name_th": product_name,
        "target_audience_th": audience,
        "compliance_audit": {
            "disclosure_verified": False,
            "altered_synthetic_content_flag": True,
            "prohibited_claims_checked": False,
        },
        "review_required": True,
        "youtube_longform": {
            "title": f"รีวิว {product_name} คุ้มไหม? ใช้งานจริงเป็นยังไง?",
            "description_above_fold": (
                "⚠️ หมายเหตุ: ลิงก์ด้านล่างเป็นลิงก์ Affiliate ผู้จัดทำอาจได้รับค่าคอมมิชชั่นโดยไม่มีค่าใช้จ่ายเพิ่มเติม\n"
                f"พิกัดสั่งซื้อ {product_name}: {affiliate_link}"
            ),
            "pinned_comment": f"📌 พิกัด {product_name} (ลิงก์ Affiliate): {affiliate_link}",
            "scenes": [
                {
                    "scene_id": 1,
                    "section_name": "ปัญหาที่พบบ่อยก่อนใช้งาน",
                    "timestamp_range": "0:00 - 0:15",
                    "visual_broll_prompt": f"Creator demonstrating problem solved by {product_name}",
                    "voiceover_text": f"เคยเจอปัญหานี้ไหมครับ วันนี้มารีวิว {product_name} แบบใช้งานจริง",
                },
                {
                    "scene_id": 2,
                    "section_name": "สรุปความคุ้มค่าและพิกัดสั่งซื้อ",
                    "timestamp_range": "0:15 - 0:30",
                    "visual_broll_prompt": f"Clean studio shot of {product_name}",
                    "voiceover_text": f"ใครสนใจ {product_name} ดูรายละเอียดได้ที่ลิงก์ Affiliate ใต้คลิปครับ",
                },
            ],
        },
        "tiktok_shop_short": {
            "commercial_label_type": "branded_content",
            "caption": f"#โฆษณา รีวิว {product_name} ใช้งานจริง พิกัดตะกร้าเหลือง!",
            "hashtags": ["#โฆษณา", "#รีวิวของดี", "#ป้ายยา"],
            "beats": [
                {
                    "beat_id": 1,
                    "time_window": "0:00 - 0:06",
                    "visual_broll_prompt": f"Close up {product_name}",
                    "voiceover_text": f"ป้ายยา {product_name} ตัวนี้เลยครับ ใช้งานง่ายมาก",
                    "on_screen_text": f"{product_name} ใช้ดีบอกต่อ!",
                },
                {
                    "beat_id": 2,
                    "time_window": "0:06 - 0:15",
                    "visual_broll_prompt": "Pointing toward bottom-left TikTok Shop basket area",
                    "voiceover_text": "ปักพิกัดไว้ให้แล้วในตะกร้าเหลืองมุมซ้ายล่าง กดสั่งได้เลยครับ",
                    "on_screen_text": "กดสั่งที่ตะกร้าเหลืองมุมซ้ายล่าง 👇",
                },
            ],
        },
        "youtube_shorts_repurpose": {
            "final_cta_voiceover": f"ใครสนใจ {product_name} แปะลิงก์ Affiliate ไว้ให้ในคอมเมนต์ปักหมุดครับ",
            "final_cta_on_screen": "พิกัดสั่งซื้อในคอมเมนต์ปักหมุด 👇",
            "pinned_comment": f"📌 พิกัด {product_name} (ลิงก์ Affiliate): {affiliate_link}",
        },
    }


def main() -> None:
    parser = argparse.ArgumentParser(description="Generate storyboard_th.json for a product.")
    parser.add_argument("--product-name", required=True)
    parser.add_argument("--audience", default="ผู้ใช้งานทั่วไปในไทย")
    parser.add_argument("--output", type=Path, default=Path("storyboard_th.json"))
    args = parser.parse_args()

    sb = build_storyboard(args.product_name, args.audience)
    args.output.write_text(json.dumps(sb, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"[OK] Wrote {args.output}")


if __name__ == "__main__":
    main()
