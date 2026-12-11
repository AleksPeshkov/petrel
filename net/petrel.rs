use std::f64::consts::PI;
use acyclib::device::tensor::rng;
use bullet_lib::{
    game::inputs::Chess768hm,
    nn::{InitSettings, Shape, optimiser::{AdamW, AdamWParams}},
    trainer::{
        save::SavedFormat,
        schedule::{TrainingSchedule, TrainingSteps, lr, wdl},
        settings::LocalSettings,
    },
    value::{ValueTrainerBuilder, loader::DirectSequentialDataLoader},
};

fn main() {
    const CPU_THREADS: usize = 16;
    const LOSS_POW: f32 = 2.3;

    const ACC_NEURONS: usize = 1024;
    const UNIT_SIZE: usize = 2;
    const ACC_UNITS: usize = ACC_NEURONS / UNIT_SIZE; // number of double neuron activation units
    const VECTOR_LANES: usize = 16;

    const QW0: f32 = 1024.0; // seems safe and large enough for 16-bit accumulator
    const WDL: f32 = 400.0;  // implicit output conversion 1.0 = 400 centipawns
    const QW1: f32 = 64.0 * WDL; // 2^6 * WDL = 25600

    let mut trainer = ValueTrainerBuilder::default().use_threads(CPU_THREADS/2)
        .optimiser(AdamW).loss_fn(|output, target| output.sigmoid().power_error(target, LOSS_POW))
        .save_format(&[
            SavedFormat::id("l0xw").transform(|store, inputs_x| {
                let mut outputs = vec![0.0; 768*ACC_NEURONS];
                let inputs_y = &store.get("l0yw").values;
                let engine: [usize; 6] = [4, 3, 2, 1, 0, 5]; // pnbrqk -> qrbnpk

                for side in 0..2 {
                    for piece in 0..6 {
                        for square in 0..64 {
                            let units_fi = (side*6*64 + piece*64 + square) * ACC_UNITS;

                            // pnbrqk -> qrbnpk; A1 = 0 -> H8 = 0
                            let to_fi = (engine[piece]*128 + side*64 + (square^63)) * ACC_NEURONS;

                            for i in 0..ACC_UNITS {
                                let n = i / VECTOR_LANES;
                                let lane = i % VECTOR_LANES;

                                // UnitX -> u = 0
                                let to_x = (n*UNIT_SIZE + 0) * VECTOR_LANES + lane;
                                outputs[to_fi + to_x] = inputs_x[units_fi + i];

                                // UnitY -> u = 1
                                let to_y = (n*UNIT_SIZE + 1) * VECTOR_LANES + lane;
                                outputs[to_fi + to_y] = inputs_y[units_fi + i];
                            }
                        }
                    }
                }
                outputs
            }).quantise::<i16>(QW0),

            SavedFormat::id("l1w").transform(|_, inputs| {
                let mut outputs = vec![0.0; 2*ACC_NEURONS];
                for side in 0..2 {
                    let side_offset = side * ACC_NEURONS;

                    for u in 0..UNIT_SIZE {
                        let from = side_offset + u*ACC_UNITS;

                        for i in 0..ACC_UNITS {
                            let n = i / VECTOR_LANES; // AccIndex
                            let lane = i % VECTOR_LANES;
                            let to = side_offset + (n*UNIT_SIZE + u) * VECTOR_LANES + lane;

                            outputs[to] = inputs[from + i];
                        }
                    }
                }
                outputs
            }).quantise::<i16>(QW1),
        ])
        .inputs(Chess768hm).dual_perspective()
        .build(|builder, my_inputs, op_inputs| {
            let q0 = 1.0 / 64.0;
            let mut w0x = rng::vec_f32(768*ACC_UNITS, 0.0, q0, true);
            let mut w0y = rng::vec_f32(768*ACC_UNITS, 0.0, q0 / 2.0, true);
            {
                // x,y correlation
                for j in 0..768*ACC_UNITS { w0y[j] += w0x[j]; }

                for side in 0..2 {
                    let piece = 5; // King
                    for square in 0..64 {
                        let fi = (side*6*64 + piece*64 + square) * ACC_UNITS;
                        // embed bias into both kings squares weights
                        // actual full bias is 2*q0
                        for i in 0..ACC_UNITS {
                            w0x[fi + i] += q0;
                            w0y[fi + i] += q0 / 2.0;
                        }
                    }
                }
            }
            let l0xw = builder.new_weights("l0xw", Shape::new(ACC_UNITS, 768), InitSettings::Vector{ vector: w0x });
            let l0yw = builder.new_weights("l0yw", Shape::new(ACC_UNITS, 768), InitSettings::Vector{ vector: w0y });

            let mut l1w_init = vec![0.0; 2*ACC_NEURONS];
            {
                let w1 = 1.0 / 64.0;
                let signs = [(w1, w1), (-w1, -w1), (w1, -w1), (-w1, w1)];

                for i in 0..ACC_UNITS {
                    let (wa, wb) = signs[i % 4];
                    l1w_init[i] = wa;
                    l1w_init[i + ACC_UNITS] = wb;
                }

                // my/op antisymmetry
                for i in 0..ACC_NEURONS { l1w_init[i + ACC_NEURONS] = -l1w_init[i]; }
            }
            let l1w = builder.new_weights("l1w", Shape::new(1, 2*ACC_NEURONS), InitSettings::Vector{ vector: l1w_init });

            let rxm = l0xw.matmul(my_inputs).relu(); let rxo = l0xw.matmul(op_inputs).relu();
            let rym = l0yw.matmul(my_inputs).relu(); let ryo = l0yw.matmul(op_inputs).relu();

            let ram = rxm - rym; let rao = rxo - ryo;
            let qam = ram.sqrrelu(); let qao = rao.sqrrelu();
            let qbm = (-ram).sqrrelu(); let qbo = (-rao).sqrrelu();
            let qm = qam.concat(qbm); let qo = qao.concat(qbo);

            // A*r(rx-ry)^2 + B*r(ry-rx)^2
            l1w.matmul(qm.concat(qo))
        });

    let data_set_eval_scale: f32 = 800.0;
    let data_set: &[&str] = &[
        "data/test77nov-unfilt-test79-maraprmay-v6-dd.skip-see-ge0.wdl-pdist.iter-1.bullet.bin",
        "data/test77nov-unfilt-test79-maraprmay-v6-dd.skip-see-ge0.wdl-pdist.iter-2.bullet.bin",
        "data/test77nov-unfilt-test79-maraprmay-v6-dd.skip-see-ge0.wdl-pdist.iter-3.bullet.bin",
        "data/test77nov-unfilt-test79-maraprmay-v6-dd.skip-see-ge0.wdl-pdist.iter-4.bullet.bin",
        "data/test77nov-unfilt-test79-maraprmay-v6-dd.skip-see-ge0.wdl-pdist.iter-5.bullet.bin",
        "data/test77nov-unfilt-test79-maraprmay-v6-dd.skip-see-ge0.wdl-pdist.iter-6.bullet.bin",
        "data/test77nov-unfilt-test79-maraprmay-v6-dd.skip-see-ge0.wdl-pdist.iter-7.bullet.bin",
        "data/test77nov-unfilt-test79-maraprmay-v6-dd.skip-see-ge0.wdl-pdist.iter-8.bullet.bin",
        "data/test77nov-unfilt-test79-maraprmay-v6-dd.skip-see-ge0.wdl-pdist.iter-9.bullet.bin",
        "data/test77nov-unfilt-test79-maraprmay-v6-dd.skip-see-ge0.wdl-pdist.iter-10.bullet.bin",
        "data/test77nov-unfilt-test79-maraprmay-v6-dd.skip-see-ge0.wdl-pdist.iter-11.bullet.bin",
        "data/test77nov-unfilt-test79-maraprmay-v6-dd.skip-see-ge0.wdl-pdist.iter-12.bullet.bin",
    ];
    let data_loader = DirectSequentialDataLoader::new(data_set);
    let settings = LocalSettings{ threads: CPU_THREADS/2, test_set: None, output_directory: "checkpoints", batch_queue_size: 256 };

    fn find_lr_schedules(
        cos_start_sb: usize, exp_start_sb: usize, exp_final_sb: usize,
        cos_initial_lr: f64, exp_initial_lr: f64, exp_final_lr: f64,
    ) -> (lr::RangedCosineDecayLR, lr::RangedExponentialDecayLR) {
        assert!(cos_start_sb + 1 < exp_start_sb && exp_start_sb < exp_final_sb, "Invalid superbatch bounds");
        assert!(exp_final_lr < exp_initial_lr && exp_initial_lr < cos_initial_lr, "Invalid LR values");

        // Relative duration from cosine origin to the handoff point
        let exp_start_ds = exp_start_sb - cos_start_sb;

        // Half-cosine basis: 0.5 * (1 - cos(pi * t / T)) = sin^2(0.5 * pi * t / T) in [0, 1]
        fn cos_decay(elapsed_ds: usize, period_ds: usize) -> f64 {
            let half_angle_rad = 0.5 * PI * (elapsed_ds as f64) / (period_ds as f64);
            half_angle_rad.sin().powi(2)
        }

        // C0 value continuity: solves L0 - (L0 - L_end) * f(t_j) = L_j for virtual baseline L_end
        let cos_lr = |cos_end_ds: usize| -> f64 {
            let end_decay = cos_decay(exp_start_ds, cos_end_ds);
            cos_initial_lr - (cos_initial_lr - exp_initial_lr) / end_decay
        };

        // Backward extrapolation of exponential curve one step before junction: L_j * (L_j / L_f)^(1 / T_exp)
        let exp_junction_lr = exp_initial_lr * (exp_initial_lr / exp_final_lr).powf(1.0 / (exp_final_sb - exp_start_sb) as f64);

        // Discrete C1 slope mismatch: |L_cos(t_j - 1) - L_exp(t_j - 1)| given L_cos(t_j) = L_exp(t_j)
        let junction_error_lr = |cos_end_ds: usize, cos_end_lr: f64| -> f64 {
            let junction_ds = exp_start_ds - 1;
            let junction_decay = cos_decay(junction_ds, cos_end_ds);
            let cos_junction_lr = cos_initial_lr - (cos_initial_lr - cos_end_lr) * junction_decay;
            (cos_junction_lr - exp_junction_lr).abs()
        };

        // Minimizes discrete first-derivative error over integer virtual periods T >= t_j
        let mut cos_end_ds = exp_start_ds;
        let mut cos_end_lr = cos_lr(cos_end_ds);
        let mut error = junction_error_lr(cos_end_ds, cos_end_lr);
        loop {
            let next_ds = cos_end_ds + 1;
            let next_lr = cos_lr(next_ds);
            let next_error = junction_error_lr(next_ds, next_lr);

            if next_error >= error { break; }
            assert!(next_lr >= 0.0, "Impossible to solve junction: cosine decay LR cannot reach exponential decay LR");

            cos_end_ds = next_ds;
            cos_end_lr = next_lr;
            error = next_error;
        }

        let cos_lr_schedule = lr::RangedCosineDecayLR {
            start_superbatch: cos_start_sb,
            end_superbatch: cos_start_sb + cos_end_ds,
            initial_lr: cos_initial_lr as f32,
            final_lr: cos_end_lr as f32,
        };

        let exp_lr_schedule = lr::RangedExponentialDecayLR {
            start_superbatch: exp_start_sb,
            end_superbatch: exp_final_sb,
            initial_lr: exp_initial_lr as f32,
            final_lr: exp_final_lr as f32,
        };

        (cos_lr_schedule, exp_lr_schedule)
    }

    let batch_size = 16_384 / 4;
    let batches_per_superbatch = 6_104 * 4;

    const MW1: f32 = 32767.0 / QW1; // 1.279960938
    trainer.optimiser.set_params_for_weight("l0xw", AdamWParams{ decay: 0.002, beta1: 0.9, beta2: 0.9999, min_weight: -4.0, max_weight: 4.0 });
    trainer.optimiser.set_params_for_weight("l0yw", AdamWParams{ decay: 0.002, beta1: 0.9, beta2: 0.9999, min_weight: -4.0, max_weight: 4.0 });
    trainer.optimiser.set_params_for_weight("l1w",  AdamWParams{ decay: 0.015, beta1: 0.9, beta2: 0.9999, min_weight: -MW1, max_weight: MW1 });

    let cos_start_sb = 1;
    let cos_initial_lr: f64 = 8e-4;
    let exp_final_sb = 241;
    let exp_final_lr: f64 = 1e-5;

    let exp_initial_lr = cos_initial_lr * 0.5;
    let num_halvings = (exp_initial_lr / exp_final_lr).log2();

    // Continuous C2 ratio: T_cos / T_half = pi / (2 * ln(2))
    let total_ds = (exp_final_sb - cos_start_sb) as f64;
    let c2_factor = PI / (2.0 * 2.0_f64.ln());
    let implied_half_life = total_ds / (c2_factor + num_halvings);

    // Exact discrete secant bound: 1 + sin(pi / (2 * t_j)) >= (L_j / L_f)^(1 / T_exp)
    let exp_step_ratio = 2.0_f64.powf(1.0 / implied_half_life);
    let max_discrete_cos_ds = PI / (2.0 * (exp_step_ratio - 1.0).asin());
    let exp_start_sb = cos_start_sb + max_discrete_cos_ds.floor() as usize;

    let (cos_lr_schedule, exp_lr_schedule) = find_lr_schedules(
        cos_start_sb, exp_start_sb, exp_final_sb,
        cos_initial_lr, exp_initial_lr, exp_final_lr,
    );

    let _cos_schedule = TrainingSchedule {
        net_id: "e240".to_string(),
        eval_scale: data_set_eval_scale,
        steps: TrainingSteps{ batch_size, batches_per_superbatch, start_superbatch: cos_start_sb, end_superbatch: exp_start_sb - 1 },
        wdl_scheduler: wdl::ConstantWDL{ value: 0.0 },
        lr_scheduler: cos_lr_schedule,
        save_rate: 10,
    };
    //trainer.run(&cos_schedule, &settings, &data_loader);

    let exp_schedule = TrainingSchedule {
        net_id: "f240".to_string(),
        eval_scale: data_set_eval_scale,
        steps: TrainingSteps{ batch_size, batches_per_superbatch, start_superbatch: exp_start_sb, end_superbatch: exp_final_sb - 1 },
        wdl_scheduler: wdl::RangedLinearDecayWDL{ initial_wdl: 0.0, final_wdl: 0.20, start_superbatch: exp_start_sb, end_superbatch: exp_final_sb - 1 },
        lr_scheduler: exp_lr_schedule,
        save_rate: 10,
    };
    trainer.load_from_checkpoint("checkpoints/e240-70/");
    trainer.run(&exp_schedule, &settings, &data_loader);

/*
    let extra_sb = 40;
    let tail_start_sb = exp_final_sb;
    let tail_final_sb = tail_start_sb + extra_sb;

    // Preserves constant logarithmic slope: L(t + dt) = L(t) * (L_f / L_i)^(dt / T_exp)
    let tail_final_lr = exp_final_lr
        * (exp_final_lr / exp_initial_lr).powf(extra_sb as f64 / (exp_final_sb - exp_start_sb) as f64);

    let tail_lr_schedule = lr::RangedExponentialDecayLR {
        start_superbatch: tail_start_sb,
        end_superbatch: tail_final_sb,
        initial_lr: exp_final_lr as f32,
        final_lr: tail_final_lr as f32,
    };

    let tail_schedule = TrainingSchedule {
        net_id: "999".to_string(),
        eval_scale: data_set_eval_scale,
        steps: TrainingSteps { batch_size, batches_per_superbatch, start_superbatch: tail_start_sb, end_superbatch: tail_final_sb - 1 },
        wdl_scheduler: wdl::ConstantWDL { value: 0.0 },
        lr_scheduler: tail_lr_schedule,
        save_rate: 10,
    };
    //trainer.load_from_checkpoint("checkpoints/b-12/");
    trainer.run(&tail_schedule, &settings, &data_loader);
*/
}
